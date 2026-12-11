#include <Arduino.h>
#include <string.h>

#include "duco_types.h"

#ifndef DUCO_ENABLE_USB_MINING
#define DUCO_ENABLE_USB_MINING 0
#endif

// Forward-declared so the Arduino prototype generator can emit
// bleOnWritten / bleOnSubscribed / bleOnUnsubscribed prototypes before
// <BLEPeripheral.h> is included (references only need the class names).
class BLECentral;
class BLECharacteristic;

//==============================================================================
// BLE is the default mining transport. USB job ingestion is opt-in at build
// time so attaching DAPLink cannot silently route jobs around the BLE bridge.
//==============================================================================

static uint8_t gRxBuffer[kRxBufferSize];
static uint8_t gRxSource[kRxBufferSize];
static volatile uint16_t gRxHead = 0;
static volatile uint16_t gRxTail = 0;
static volatile bool gRxOverflow = false;

static inline bool rxBufferEmpty() {
  return gRxHead == gRxTail;
}

static inline uint16_t rxBufferCount() {
  return (uint16_t)((gRxHead + kRxBufferSize - gRxTail) % kRxBufferSize);
}

static inline bool rxBufferFull() {
  return rxBufferCount() == (kRxBufferSize - 1);
}

// Push one byte into the shared receive buffer.  Returns false on overflow.
// Called from transport receive paths (USB Serial.available(), BLE written()).
static bool rxBufferPush(uint8_t byteValue, uint8_t transportIndex) {
  if (rxBufferFull()) {
    gRxOverflow = true;
    return false;
  }
  gRxBuffer[gRxHead] = byteValue;
  gRxSource[gRxHead] = transportIndex;
  gRxHead = (uint16_t)((gRxHead + 1U) % kRxBufferSize);
  return true;
}

// Pop one byte from the shared receive buffer.  Returns -1 when empty.
// Called by receiveByte() / the parser.
static int rxBufferPop(uint8_t *transportIndex) {
  if (rxBufferEmpty()) {
    return -1;
  }
  const uint8_t byteValue = gRxBuffer[gRxTail];
  if (transportIndex != NULL) {
    *transportIndex = gRxSource[gRxTail];
  }
  gRxTail = (uint16_t)((gRxTail + 1U) % kRxBufferSize);
  return (int)byteValue;
}

static inline bool rxOverflow() {
  return gRxOverflow;
}

static inline void rxClearOverflow() {
  gRxOverflow = false;
}
// Active transport index. USB mining must be explicitly enabled at build time.
static uint8_t gActiveTransport =
    DUCO_ENABLE_USB_MINING ? kTransportUsbSerial : kTransportBle;

// Transport selected for the current job's response.  Results go back on the
// same transport that delivered the job, so AVR Miner sees a clean
// request/response on one endpoint.
static uint8_t gResponseTransport =
    DUCO_ENABLE_USB_MINING ? kTransportUsbSerial : kTransportBle;
static uint8_t gPendingTransport =
    DUCO_ENABLE_USB_MINING ? kTransportUsbSerial : kTransportBle;

static void serviceParserInput();

//==============================================================================
// USB Serial transport (disabled for mining unless explicitly enabled).
//==============================================================================

static bool usbSerialAvailable() {
#if DUCO_ENABLE_USB_MINING
  return Serial.available() > 0;
#else
  return false;
#endif
}

static int usbSerialRead() {
#if DUCO_ENABLE_USB_MINING
  return (int)Serial.read();
#else
  return -1;
#endif
}

static bool usbSerialWriteByte(uint8_t byteValue) {
#if DUCO_ENABLE_USB_MINING
  return Serial.write(byteValue) == 1;
#else
  (void)byteValue;
  return false;
#endif
}

static bool usbSerialWriteStr(const char* str) {
#if DUCO_ENABLE_USB_MINING
  return Serial.write((const uint8_t*)str, strlen(str)) == strlen(str);
#else
  (void)str;
  return false;
#endif
}

static bool usbSerialWriteRaw(const uint8_t* data, size_t length) {
#if DUCO_ENABLE_USB_MINING
  return Serial.write(data, length) == length;
#else
  (void)data;
  (void)length;
  return false;
#endif
}

static void usbSerialFlush() {
#if DUCO_ENABLE_USB_MINING
  Serial.flush();
#endif
}

static bool usbSerialConnected() {
#if DUCO_ENABLE_USB_MINING
  return true;
#else
  return false;
#endif
}

static DUCOTransport gTransportUsbSerial = {
  "USB-Serial",
  usbSerialAvailable,
  usbSerialRead,
  usbSerialWriteByte,
  usbSerialWriteStr,
  usbSerialWriteRaw,
  usbSerialFlush,
  usbSerialConnected,
};

//==============================================================================
// BLE transport (stub in Stage 2; completed in Stage 3).
//==============================================================================

// Forward declarations of the BLE transport I/O functions (defined below,
// after bleRxPartial/bleTxQueue).  Used by gTransportBle below.
static bool bleTransportAvailable();
static int bleTransportRead();
static bool bleTransportWriteByte(uint8_t);
static bool bleTransportWriteStr(const char*);
static bool bleTransportWriteRaw(const uint8_t*, size_t);
static void bleTransportFlush();
static bool bleTransportConnected();

static DUCOTransport gTransportBle = {
  "BLE-UART",
  bleTransportAvailable,
  bleTransportRead,
  bleTransportWriteByte,
  bleTransportWriteStr,
  bleTransportWriteRaw,
  bleTransportFlush,
  bleTransportConnected,
};

static DUCOTransport* gTransports[kTransportCount] = {
  &gTransportUsbSerial,
  &gTransportBle,
};

// Select the transport to use for reading input and writing output.
static inline DUCOTransport* activeTransport() {
  return gTransports[gActiveTransport];
}

static inline DUCOTransport* responseTransport() {
  return gTransports[gResponseTransport];
}

// BLE writes enqueue bytes from the BLEPeripheral event callback. USB input is
// serviced only in a build that explicitly enables USB mining.
// Returns the number of bytes moved.  Bounded so one transport cannot
// starve the other or the mining loop.
// Records which transport delivered data so results go back on the same
// endpoint that delivered the job.
static uint8_t serviceTransportInput(uint8_t transportIndex, uint8_t budget) {
  DUCOTransport* transport = gTransports[transportIndex];
  uint8_t moved = 0;
  while (budget != 0 && transport->available()) {
    const int byteValue = transport->read();
    if (byteValue < 0) {
      break;
    }
    if (!rxBufferPush((uint8_t)byteValue, transportIndex)) {
      // Overflow recorded in rxBufferPush(); stop this transport.
      break;
    }
    --budget;
    ++moved;
  }
  return moved;
}

// Service all transports into the shared RX buffer.  Call from loop().
static void serviceAllTransportInput() {
#if DUCO_ENABLE_USB_MINING
  serviceTransportInput(kTransportUsbSerial, kSerialBudget);
#endif
}

// Pick the active transport, falling back only to the configured build default.
static void selectActiveTransport() {
  for (uint8_t i = 0; i < kTransportCount; ++i) {
#if !DUCO_ENABLE_USB_MINING
    if (i == kTransportUsbSerial) {
      continue;
    }
#endif
    if (gTransports[i]->available()) {
      gActiveTransport = i;
      return;
    }
  }
  gActiveTransport =
      DUCO_ENABLE_USB_MINING ? kTransportUsbSerial : kTransportBle;
}

// Record which transport should receive the response for the current job.
// Called by the parser when a complete job is accepted.
static void noteResponseTransport(uint8_t transportIndex) {
  gResponseTransport = transportIndex;
}

// Write a result string on the response transport.
static bool transportSendResultStr(const char* str) {
  return responseTransport()->writeStr(str);
}

static bool transportSendResultByte(uint8_t byteValue) {
  return responseTransport()->writeByte(byteValue);
}

static bool transportSendResultRaw(const uint8_t* data, size_t length) {
  return responseTransport()->writeRaw(data, length);
}

static void transportSendResultFlush() {
  responseTransport()->flush();
}

//==============================================================================
// Existing DUCO-S1 mining logic — unchanged except I/O now goes through the
// transport abstraction instead of Serial directly.
//
// Types and constants now come from duco_types.h (shared with Stage 3 BLE
// transport so USB and BLE use identical types).
//==============================================================================

static Field fieldWindow[3];
static char currentField[kMaxFieldChars + 1];
static uint8_t currentFieldLength = 0;
static bool currentFieldOverflow = false;
static uint8_t nextFieldSlot = 0;
static uint8_t fieldsSeen = 0;

static Job pendingJob;
static Job activeJob;
static bool pendingReady = false;
static bool active = false;
static uint32_t nextNonce = 0;
static uint32_t lastNonce = 0;
static bool searchExhausted = false;
static uint32_t jobStartMicros = 0;

// micro:bit v1.5 3x9 matrix wiring; this row/column pair is the center pixel.
static const uint8_t kLedMatrixRowPins[3] = {26, 27, 28};
static const uint8_t kLedMatrixColumnPins[9] = {3, 4, 10, 23, 24, 25, 9, 7, 6};
static const uint8_t kMiningLedRowPin = kLedMatrixRowPins[1];
static const uint8_t kMiningLedColumnPin = kLedMatrixColumnPins[3];
static const uint32_t kMiningLedBlinkPhaseMs = 100UL;
static const uint32_t kMiningLedScanStepUs = 1000UL;
static bool gMiningLedPulseOn = false;
static bool gMiningLedPixelOn = false;
static uint32_t gMiningLedNextToggleMs = 0;
static uint32_t gMiningLedNextScanUs = 0;
static uint8_t gMiningLedScanRow = 0;

static void setMiningLedPixel(bool on) {
  if (on == gMiningLedPixelOn) {
    return;
  }
  if (on) {
    digitalWrite(kMiningLedColumnPin, LOW);
    digitalWrite(kMiningLedRowPin, HIGH);
  } else {
    digitalWrite(kMiningLedRowPin, LOW);
    digitalWrite(kMiningLedColumnPin, HIGH);
  }
  gMiningLedPixelOn = on;
}

static void miningLedSetup() {
  for (uint8_t i = 0; i < sizeof(kLedMatrixRowPins); ++i) {
    pinMode(kLedMatrixRowPins[i], OUTPUT);
    digitalWrite(kLedMatrixRowPins[i], LOW);
  }
  for (uint8_t i = 0; i < sizeof(kLedMatrixColumnPins); ++i) {
    pinMode(kLedMatrixColumnPins[i], OUTPUT);
    digitalWrite(kLedMatrixColumnPins[i], HIGH);
  }
}

static void noteMiningActivity() {
  gMiningLedPulseOn = true;
  gMiningLedNextToggleMs = (uint32_t)millis() + kMiningLedBlinkPhaseMs;
  gMiningLedNextScanUs = (uint32_t)micros();
  gMiningLedScanRow = 0;
}

static bool ledDeadlineReached(uint32_t now, uint32_t deadline) {
  return (int32_t)(now - deadline) >= 0;
}

static void serviceMiningLed() {
  const uint32_t nowMs = (uint32_t)millis();
  if (active && ledDeadlineReached(nowMs, gMiningLedNextToggleMs)) {
    gMiningLedPulseOn = !gMiningLedPulseOn;
    gMiningLedNextToggleMs = nowMs + kMiningLedBlinkPhaseMs;
    if (gMiningLedPulseOn) {
      gMiningLedNextScanUs = (uint32_t)micros();
      gMiningLedScanRow = 0;
    }
  } else if (!active && gMiningLedPulseOn &&
             ledDeadlineReached(nowMs, gMiningLedNextToggleMs)) {
    gMiningLedPulseOn = false;
  }

  if (!gMiningLedPulseOn) {
    setMiningLedPixel(false);
    gMiningLedScanRow = 0;
    return;
  }

  const uint32_t nowUs = (uint32_t)micros();
  if (!ledDeadlineReached(nowUs, gMiningLedNextScanUs)) {
    return;
  }
  gMiningLedNextScanUs = nowUs + kMiningLedScanStepUs;
  setMiningLedPixel(gMiningLedScanRow == 1);
  gMiningLedScanRow = (uint8_t)((gMiningLedScanRow + 1U) % 3U);
}

static inline uint32_t rotateLeft(uint32_t value, uint8_t bits) {
  return (value << bits) | (value >> (32U - bits));
}

static void sha1OneBlock(const uint8_t *message, uint8_t length, uint8_t digest[kHashBytes]) {
  uint32_t words[16];
  uint32_t state[5] = {
    0x67452301UL, 0xefcdab89UL, 0x98badcfeUL,
    0x10325476UL, 0xc3d2e1f0UL
  };
  uint8_t block[64];

  memset(block, 0, sizeof(block));
  if (length != 0) {
    memcpy(block, message, length);
  }
  block[length] = 0x80;
  const uint32_t bitLength = (uint32_t)length * 8UL;
  block[60] = (uint8_t)(bitLength >> 24);
  block[61] = (uint8_t)(bitLength >> 16);
  block[62] = (uint8_t)(bitLength >> 8);
  block[63] = (uint8_t)bitLength;

  for (uint8_t i = 0; i < 16; ++i) {
    const uint8_t offset = (uint8_t)(i * 4U);
    words[i] = ((uint32_t)block[offset] << 24) |
               ((uint32_t)block[offset + 1] << 16) |
               ((uint32_t)block[offset + 2] << 8) |
               (uint32_t)block[offset + 3];
  }

  uint32_t a = state[0];
  uint32_t b = state[1];
  uint32_t c = state[2];
  uint32_t d = state[3];
  uint32_t e = state[4];

  for (uint8_t i = 0; i < 80; ++i) {
    if (i >= 16) {
      words[i & 15U] = rotateLeft(
          words[(i - 3U) & 15U] ^ words[(i - 8U) & 15U] ^
          words[(i - 14U) & 15U] ^ words[(i - 16U) & 15U], 1);
    }

    uint32_t function;
    uint32_t constant;
    if (i < 20) {
      function = (b & c) | ((~b) & d);
      constant = 0x5a827999UL;
    } else if (i < 40) {
      function = b ^ c ^ d;
      constant = 0x6ed9eba1UL;
    } else if (i < 60) {
      function = (b & c) | (b & d) | (c & d);
      constant = 0x8f1bbcdcUL;
    } else {
      function = b ^ c ^ d;
      constant = 0xca62c1d6UL;
    }

    const uint32_t temporary =
        rotateLeft(a, 5) + function + e + constant + words[i & 15U];
    e = d;
    d = c;
    c = rotateLeft(b, 30);
    b = a;
    a = temporary;
  }

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  for (uint8_t i = 0; i < 5; ++i) {
    const uint32_t word = state[i];
    const uint8_t offset = (uint8_t)(i * 4U);
    digest[offset] = (uint8_t)(word >> 24);
    digest[offset + 1] = (uint8_t)(word >> 16);
    digest[offset + 2] = (uint8_t)(word >> 8);
    digest[offset + 3] = (uint8_t)word;
  }
}

static bool hashMatchesTarget(const uint8_t digest[kHashBytes], const char target[kHashHexChars + 1]) {
  for (uint8_t i = 0; i < kHashBytes; ++i) {
    if (kHexDigits[digest[i] >> 4] != target[i * 2] ||
        kHexDigits[digest[i] & 0x0f] != target[i * 2 + 1]) {
      const char high = (char)((target[i * 2] >= 'A' && target[i * 2] <= 'F')
                                   ? target[i * 2] + ('a' - 'A')
                                   : target[i * 2]);
      const char low = (char)((target[i * 2 + 1] >= 'A' && target[i * 2 + 1] <= 'F')
                                  ? target[i * 2 + 1] + ('a' - 'A')
                                  : target[i * 2 + 1]);
      if (kHexDigits[digest[i] >> 4] != high ||
          kHexDigits[digest[i] & 0x0f] != low) {
        return false;
      }
    }
  }
  return true;
}

static bool isHexHash(const Field &field) {
  if (field.overflow || field.length != kHashHexChars) {
    return false;
  }
  for (uint8_t i = 0; i < kHashHexChars; ++i) {
    const char c = field.value[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

static bool parseDifficulty(const Field &field, uint32_t *difficulty) {
  if (field.overflow || field.length == 0 || field.length > 10) {
    return false;
  }
  uint32_t value = 0;
  for (uint8_t i = 0; i < field.length; ++i) {
    const char c = field.value[i];
    if (c < '0' || c > '9') {
      return false;
    }
    const uint8_t digit = (uint8_t)(c - '0');
    if (value > (UINT32_MAX - digit) / 10UL) {
      return false;
    }
    value = value * 10UL + digit;
  }
  *difficulty = value;
  return true;
}

static bool sameJob(const Job &left, const Job &right) {
  return left.difficulty == right.difficulty &&
         strcmp(left.previousHash, right.previousHash) == 0 &&
         strcmp(left.targetHash, right.targetHash) == 0;
}

static void acceptCompletedField() {
  Field &field = fieldWindow[nextFieldSlot];
  field.length = currentFieldLength;
  field.overflow = currentFieldOverflow;
  memcpy(field.value, currentField, currentFieldLength);
  field.value[currentFieldLength] = '\0';

  const uint8_t completedSlot = nextFieldSlot;
  nextFieldSlot = (uint8_t)((nextFieldSlot + 1U) % 3U);
  if (fieldsSeen < 3) {
    ++fieldsSeen;
  }
  currentFieldLength = 0;
  currentFieldOverflow = false;
  currentField[0] = '\0';

  if (fieldsSeen < 3) {
    return;
  }

  const uint8_t firstSlot = (uint8_t)((completedSlot + 1U) % 3U);
  const uint8_t secondSlot = (uint8_t)((completedSlot + 2U) % 3U);
  const Field &previous = fieldWindow[firstSlot];
  const Field &target = fieldWindow[secondSlot];
  const Field &difficulty = fieldWindow[completedSlot];
  if (!isHexHash(previous) || !isHexHash(target)) {
    return;
  }

  Job candidate;
  if (!parseDifficulty(difficulty, &candidate.difficulty)) {
    return;
  }
  memcpy(candidate.previousHash, previous.value, kHashHexChars + 1);
  memcpy(candidate.targetHash, target.value, kHashHexChars + 1);

  if ((active && sameJob(candidate, activeJob)) ||
      (pendingReady && sameJob(candidate, pendingJob))) {
    return;
  }
  pendingJob = candidate;
  gPendingTransport = gResponseTransport;
  pendingReady = true;
}

static void receiveByte(uint8_t byteValue) {
  if (byteValue == ',') {
    acceptCompletedField();
    return;
  }
  if (byteValue == '\r') {
    return;
  }
  if (byteValue == '\n') {
    if (currentFieldLength != 0 || currentFieldOverflow) {
      if (currentFieldOverflow) {
        transportSendResultStr("ERROR,FRAME_TOO_LONG\n");
        transportSendResultFlush();
      } else if (currentFieldLength >= 5 &&
                 memcmp(currentField, "ECHO:", 5) == 0) {
        transportSendResultRaw((const uint8_t*)currentField,
                               currentFieldLength);
        transportSendResultByte((uint8_t)'\n');
        transportSendResultFlush();
      } else {
        acceptCompletedField();
      }
    }
    currentFieldLength = 0;
    currentFieldOverflow = false;
    currentField[0] = '\0';
    nextFieldSlot = 0;
    fieldsSeen = 0;
    return;
  }
  if (byteValue < 0x20 || byteValue > 0x7e) {
    currentFieldOverflow = true;
    return;
  }
  if (currentFieldLength >= kMaxFieldChars) {
    currentFieldOverflow = true;
    return;
  }
  currentField[currentFieldLength++] = (char)byteValue;
  currentField[currentFieldLength] = '\0';
}

static void serviceParserInput() {
  for (uint16_t budget = kRxBufferSize - 1; budget != 0; --budget) {
    uint8_t source = kTransportUsbSerial;
    const int byteValue = rxBufferPop(&source);
    if (byteValue < 0) {
      break;
    }
    gResponseTransport = source;
    receiveByte((uint8_t)byteValue);
  }
}

static void beginPendingJob() {
  activeJob = pendingJob;
  gResponseTransport = gPendingTransport;
  pendingReady = false;
  active = true;
  noteMiningActivity();
  nextNonce = 0;
  lastNonce = activeJob.difficulty > UINT32_MAX / 100UL
                  ? UINT32_MAX
                  : activeJob.difficulty * 100UL;
  searchExhausted = false;
  jobStartMicros = (uint32_t)micros();
}

static uint8_t decimalToAscii(uint32_t value, char output[11]) {
  char reverse[10];
  uint8_t length = 0;
  do {
    reverse[length++] = (char)('0' + (value % 10UL));
    value /= 10UL;
  } while (value != 0 && length < sizeof(reverse));
  for (uint8_t i = 0; i < length; ++i) {
    output[i] = reverse[length - 1U - i];
  }
  output[length] = '\0';
  return length;
}

static void writeBinary(uint32_t value) {
  uint32_t mask = 0x80000000UL;
  while (mask != 0 && (value & mask) == 0) {
    mask >>= 1;
  }
  if (mask == 0) {
    transportSendResultByte((uint8_t)'0');
    return;
  }
  while (mask != 0) {
    transportSendResultByte((uint8_t)(((value & mask) != 0) ? '1' : '0'));
    mask >>= 1;
  }
}

static void writeBoardId() {
  transportSendResultStr("DUCOID");
  const uint32_t words[2] = {
    NRF_FICR->DEVICEID[0],
    NRF_FICR->DEVICEID[1]
  };
  for (uint8_t word = 0; word < 2; ++word) {
    for (int8_t shift = 28; shift >= 0; shift -= 4) {
      transportSendResultByte((uint8_t)kUpperHexDigits[(words[word] >> shift) & 0x0f]);
    }
  }
}

static void sendResult(uint32_t nonce, uint32_t elapsedMicros) {
  writeBinary(nonce);
  transportSendResultByte((uint8_t)',');
  writeBinary(elapsedMicros);
  transportSendResultByte((uint8_t)',');
  writeBoardId();
  transportSendResultByte((uint8_t)'\n');
  transportSendResultFlush();
}

static bool hashNonce(uint32_t nonce, uint8_t digest[kHashBytes]) {
  uint8_t message[kHashHexChars + 10];
  char nonceText[11];
  const uint8_t nonceLength = decimalToAscii(nonce, nonceText);
  memcpy(message, activeJob.previousHash, kHashHexChars);
  memcpy(message + kHashHexChars, nonceText, nonceLength);
  sha1OneBlock(message, (uint8_t)(kHashHexChars + nonceLength), digest);
  return hashMatchesTarget(digest, activeJob.targetHash);
}

static void mineOneCandidate() {
  if (pendingReady) {
    active = false;
    beginPendingJob();
  }
  if (!active) {
    return;
  }

  bool found = false;
  uint32_t solvedNonce = 0;
  uint8_t digest[kHashBytes];
  if (!searchExhausted) {
    solvedNonce = nextNonce;
    found = hashNonce(solvedNonce, digest);
    if (nextNonce == lastNonce) {
      searchExhausted = true;
    } else {
      ++nextNonce;
    }
  }

  serviceAllTransportInput();
  serviceParserInput();
  if (pendingReady) {
    active = false;
    return;
  }

  if (found || searchExhausted) {
    const uint32_t elapsed = (uint32_t)micros() - jobStartMicros;
    sendResult(found ? solvedNonce : 0, elapsed);
    active = false;
  }
}

static void sha1ToHex(const uint8_t digest[kHashBytes], char output[kHashHexChars + 1]) {
  for (uint8_t i = 0; i < kHashBytes; ++i) {
    output[i * 2] = kHexDigits[digest[i] >> 4];
    output[i * 2 + 1] = kHexDigits[digest[i] & 0x0f];
  }
  output[kHashHexChars] = '\0';
}

static bool sha1SelfTest() {
  static const uint8_t expectedEmpty[kHashBytes] = {
    0xda,0x39,0xa3,0xee,0x5e,0x6b,0x4b,0x0d,0x32,0x55,
    0xbf,0xef,0x95,0x60,0x18,0x90,0xaf,0xd8,0x07,0x09
  };
  static const uint8_t expectedAbc[kHashBytes] = {
    0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,
    0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d
  };
  static const char startupPrevious[] = "ba29a15896fd2d792d5c4b60668bf2b9feebc51d";
  static const char startupExpected[] = "d0beba883d7e8cd119ea2b0e09b78f60f29e0968";
  static const char zeroNonceExpected[] = "eef42ae8318b13a6dc80d10bd8d7fa39e7525844";
  static const char maxNonceExpected[] = "048b98c3b5e58e1237f6ba68b73a9b113a6c0a3e";
  uint8_t digest[kHashBytes];
  char actual[kHashHexChars + 1];
  static const uint8_t abc[] = {'a', 'b', 'c'};

  sha1OneBlock(NULL, 0, digest);
  if (memcmp(digest, expectedEmpty, kHashBytes) != 0) {
    return false;
  }
  sha1OneBlock(abc, sizeof(abc), digest);
  if (memcmp(digest, expectedAbc, kHashBytes) != 0) {
    return false;
  }

  uint8_t message[kHashHexChars + 10];
  memcpy(message, startupPrevious, kHashHexChars);
  memcpy(message + kHashHexChars, "50", 2);
  sha1OneBlock(message, kHashHexChars + 2, digest);
  sha1ToHex(digest, actual);
  if (strcmp(actual, startupExpected) != 0) {
    return false;
  }

  memset(message, '0', kHashHexChars);
  memcpy(message + kHashHexChars, "0", 1);
  sha1OneBlock(message, kHashHexChars + 1, digest);
  sha1ToHex(digest, actual);
  if (strcmp(actual, zeroNonceExpected) != 0) {
    return false;
  }

  memcpy(message + kHashHexChars, "4294967295", 10);
  sha1OneBlock(message, kHashHexChars + 10, digest);
  sha1ToHex(digest, actual);
  if (strcmp(actual, maxNonceExpected) != 0) {
    return false;
  }

  memcpy(message, startupPrevious, kHashHexChars);
  memcpy(message + kHashHexChars, "50", 2);
  sha1OneBlock(message, kHashHexChars + 2, digest);
  sha1ToHex(digest, actual);
  return strcmp(actual, startupExpected) == 0;
}

//==============================================================================
// Stage 3: BLE GATT transport (DUCO-MINER UART service)
// ---------------------------------------------------------
// UUIDs (project-specific, 128-bit):
//   Service   DUCO_MINER_SERVICE_UUID   6E400001-8A2D-4C9F-B7D1-2F4E5C6A7B89
//   RX char   DUCO_MINER_RX_UUID        6E400002-8A2D-4C9F-B7D1-2F4E5C6A7B89   (write, from bridge -> miner)
//   TX char   DUCO_MINER_TX_UUID        6E400003-8A2D-4C9F-B7D1-2F4E5C6A7B89   (notify, miner -> bridge)
//
// Advertised local name: "DUCO-MINER".  MTU = 20 bytes (nRF51822 SoftDevice).
// Miner messages larger than 20 bytes are fragmented deterministically into
// 20-byte packets on TX and reassembled by RX-write-order before parsing.
// BLE is the only nRF51822 radio transport while advertising/connected: the
// separate micro:bit radio service is never enabled.
//
// Values <DUCO-S1 protocol>: byte ordering, delimiters (\r\n), line endings,
// difficulty, nonce handling and result format are identical to USB serial.
//==============================================================================

#include <BLEPeripheral.h>
#include <BLECentral.h>
#include <BLECharacteristic.h>

// nRF51822 SoftDevice built-in: default pins (-1,-1,-1).
static BLEPeripheral blePeripheral;
static BLEService bleService("6E400001-8A2D-4C9F-B7D1-2F4E5C6A7B89");
static BLECharacteristic bleRxCharacteristic("6E400002-8A2D-4C9F-B7D1-2F4E5C6A7B89", BLEWriteWithoutResponse, BLE_ATTRIBUTE_MAX_VALUE_LENGTH);
static BLEDescriptor bleRxCharDescriptor("2901", "DUCO miner RX");
static BLECharacteristic bleTxCharacteristic("6E400003-8A2D-4C9F-B7D1-2F4E5C6A7B89", BLENotify, BLE_ATTRIBUTE_MAX_VALUE_LENGTH);
static BLEDescriptor bleTxCharDescriptor("2901", "DUCO miner TX");

static volatile bool bleSubscribed = false;

// BLE transport write buffer (bounded, no dynamic allocation).
static uint8_t bleTxQueue[256];
static volatile uint16_t bleTxHead = 0;
static volatile uint16_t bleTxTail = 0;

static inline bool bleTxQueueEmpty() {
  return bleTxHead == bleTxTail;
}

static inline bool bleTxQueueFull() {
  return (uint16_t)((bleTxHead + 1U) % 256) == bleTxTail;
}

static inline bool bleTxQueuePush(uint8_t byteValue) {
  if (bleTxQueueFull()) {
    return false;
  }
  bleTxQueue[bleTxHead] = byteValue;
  bleTxHead = (uint16_t)((bleTxHead + 1U) % 256);
  return true;
}

static uint8_t bleTxQueueCopy(uint8_t* output, uint8_t capacity) {
  uint16_t cursor = bleTxTail;
  uint8_t copied = 0;
  while (copied < capacity && cursor != bleTxHead) {
    output[copied++] = bleTxQueue[cursor];
    cursor = (uint16_t)((cursor + 1U) % 256);
  }
  return copied;
}

static void bleTxQueueConsume(uint8_t length) {
  bleTxTail = (uint16_t)((bleTxTail + length) % 256);
}

// Called by BLEPeripheral when a central writes the RX characteristic.
static void bleOnWritten(BLECentral& central, BLECharacteristic& characteristic) {
  (void)central;
  const unsigned char* value = characteristic.value();
  const unsigned char length = characteristic.valueLength();
  gResponseTransport = kTransportBle;
  for (unsigned char i = 0; i < length; ++i) {
    if (!rxBufferPush((uint8_t)value[i], kTransportBle)) {
      // Overflow recorded in rxBufferPush(); stop consuming this write.
      break;
    }
  }
}

// Called by BLEPeripheral when TX notification subscription changes.
static void bleOnSubscribed(BLECentral& central, BLECharacteristic& characteristic) {
  (void)central; (void)characteristic;
  bleSubscribed = true;
}

// Called by BLEPeripheral when TX notification subscription is removed.
static void bleOnUnsubscribed(BLECentral& central, BLECharacteristic& characteristic) {
  (void)central; (void)characteristic;
  bleSubscribed = false;
}

static bool bleTransportAvailable() {
  return !rxBufferEmpty();
}

static int bleTransportRead() {
  return rxBufferPop(NULL);
}

static bool bleTransportWriteByte(uint8_t byteValue) {
  return bleTxQueuePush(byteValue);
}

static bool bleTransportWriteStr(const char* str) {
  while (*str != '\0') {
    if (!bleTxQueuePush((uint8_t)*str)) {
      return false;
    }
    ++str;
  }
  return true;
}

static bool bleTransportWriteRaw(const uint8_t* data, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    if (!bleTxQueuePush(data[i])) {
      return false;
    }
  }
  return true;
}

static void bleTransportFlush() {
  // Send at most one notification per poll so successive fragments are not
  // overwritten before the SoftDevice has a chance to deliver them.
  if (bleTxQueueEmpty() || !bleSubscribed || !blePeripheral.connected()) {
    return;
  }
  uint8_t fragment[BLE_ATTRIBUTE_MAX_VALUE_LENGTH];
  const uint8_t fragmentLen = bleTxQueueCopy(fragment, BLE_ATTRIBUTE_MAX_VALUE_LENGTH);
  if (fragmentLen != 0) {
    if (bleTxCharacteristic.setValue(fragment, fragmentLen)) {
      bleTxQueueConsume(fragmentLen);
    }
  }
}

static inline bool bleTransportConnected() {
  return blePeripheral.connected() && bleSubscribed;
}

static void blePoll() {
  blePeripheral.poll();
  bleTransportFlush();
}

static void bleSetup() {
  blePeripheral.setLocalName("DUCO-MINER");
  blePeripheral.setAdvertisedServiceUuid("6E400001-8A2D-4C9F-B7D1-2F4E5C6A7B89");
  blePeripheral.setAdvertisingInterval(50);

  blePeripheral.addAttribute(bleService);
  blePeripheral.addAttribute(bleRxCharacteristic);
  blePeripheral.addAttribute(bleRxCharDescriptor);
  blePeripheral.addAttribute(bleTxCharacteristic);
  blePeripheral.addAttribute(bleTxCharDescriptor);

  bleRxCharacteristic.setEventHandler(BLEWritten, bleOnWritten);
  bleTxCharacteristic.setEventHandler(BLESubscribed, bleOnSubscribed);
  bleTxCharacteristic.setEventHandler(BLEUnsubscribed, bleOnUnsubscribed);

  blePeripheral.begin();
  if (blePeripheral.setTxPower(4)) {
    Serial.println(F("BLE TX power configured: +4 dBm"));
  } else {
    Serial.println(F("BLE TX power configuration failed; check firmware and SoftDevice."));
  }
}

void setup() {
  Serial.begin(115200);
  miningLedSetup();
  bleSetup();
#if DUCO_RUN_SELFTEST
  const bool passed = sha1SelfTest();
#if DUCO_PROTOCOL_MODE
  (void)passed;
#else
  Serial.println(passed ? F("SELFTEST PASS") : F("SELFTEST FAIL"));
#endif
#endif
}

void loop() {
  blePoll();
  serviceAllTransportInput();
  serviceParserInput();
  selectActiveTransport();
  mineOneCandidate();
  serviceMiningLed();
}
