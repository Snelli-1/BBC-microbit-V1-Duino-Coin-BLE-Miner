#ifndef DUCO_TYPES_H
#define DUCO_TYPES_H

#include <stdint.h>
#include <string.h>

// Transport abstraction: USB serial and BLE share one parser, mining engine,
// and response formatter.  The transport layer only moves bytes; the miner
// never knows whether bytes came from USB or BLE.

static const uint8_t kTransportCount = 2;
static const uint8_t kTransportUsbSerial = 0;
static const uint8_t kTransportBle = 1;

// Bounded receive buffer shared by all transports.  No dynamic allocation.
static const uint16_t kRxBufferSize = 256;

// Mining constants (DUCO-S1 protocol).  Byte ordering, delimiters, line
// endings, difficulty handling, nonce handling and result format are
// preserved exactly from the original firmware.
static const uint8_t kHashBytes = 20;
static const uint8_t kHashHexChars = 40;
static const uint8_t kMaxFieldChars = 40;
static const uint8_t kSerialBudget = 128;
static const char kHexDigits[] = "0123456789abcdef";
static const char kUpperHexDigits[] = "0123456789ABCDEF";

struct Job {
  char previousHash[kHashHexChars + 1];
  char targetHash[kHashHexChars + 1];
  uint32_t difficulty;
};

struct Field {
  char value[kMaxFieldChars + 1];
  uint8_t length;
  bool overflow;
};

// Transport function-pointer interface.  Avoids virtual tables and dynamic
// allocation on the Cortex-M0 / nRF51822.
struct DUCOTransport {
  const char* name;
  bool (*available)();
  int (*read)();
  bool (*writeByte)(uint8_t);
  bool (*writeStr)(const char*);
  bool (*writeRaw)(const uint8_t*, size_t);
  void (*flush)();
  bool (*connected)();
};

#endif // DUCO_TYPES_H
