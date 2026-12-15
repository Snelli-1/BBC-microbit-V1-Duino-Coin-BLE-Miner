# DUCO BLE Miner - portable package

I forgot to automate the com0com setup so for now its by hand sorry in adwanced.

`miner.exe` is a self-extracting portable launcher. Copy this one executable into a writable destination folder and run it. It extracts the project, bundled Python runtime, pinned dependencies, AVR Miner, firmware, drivers, and documentation beside itself, opens the GUI, and begins first-run setup. After account setup it detects/configures the virtual COM pair, connects BLE, and starts the official miner only after bridge readiness checks. Later launches reuse local files. Keep the folder together when moving it.

## First-time setup

1. On first run, enter your Duino-Coin username and mining key in the account dialog.
2. The app stores the key using AES-256-GCM (random 256-bit data key, random 96-bit nonce, 128-bit tag); Windows DPAPI protects the data key for the current Windows user. Another Windows user or PC must enter the credentials again.
3. The app detects or provisions a com0com pair, tests bidirectional loopback, saves discovered ports, connects to the configured micro:bit BLE UART, and starts Official AVR Miner 4.3 after transport checks. If the driver is missing, Windows requests administrator approval for the bundled signed installer; UAC and driver-signing policy are not bypassed.
4. The unmodified AVR Miner requires a legacy Base64 key in `Settings.cfg`. The app writes this reversible value before startup and keeps it there. Existing settings are backed up in encrypted form before changes; protect the portable folder because Base64 is not encryption.
5. Account key validity, Internet, a BLE adapter, compatible firmware on a physical micro:bit, and a writable folder are still required. Use **ACCOUNT / KEY** to correct an invalid key. A process start alone is not proof of an accepted share.

## Requirements and limits

- 64-bit Windows 10 build 19041+ or Windows 11 x64; 32-bit Windows and Windows ARM builds are unsupported. The folder includes Python 3.14.11 x64 and pinned project dependencies. No global Python install or `.venv` is required.
- This build was verified on Windows 10 x64 build 19045. Windows 11 x64 is within the supported target, but still needs a clean-PC smoke test.
- A Bluetooth LE adapter, micro:bit hardware/firmware, a virtual COM pair, and Internet access for BLE operations and pool traffic. The bundled BLE firmware accepts jobs through GATT by default; USB/DAPLink serial is not a mining transport.
- Administrator approval is needed only when a virtual COM driver/pair must be installed. The app does not flash firmware.
- The credential-store copy is encrypted; Official AVR Miner `Settings.cfg` stores its key as reversible Base64. Protect the portable folder. Existing settings are backed up encrypted when startup configuration changes them. Logs, status and backups remain beside the project under `runtime`.
- Moving an already configured folder preserves its files. If the COM pair changes on a new PC, rerun `setup\CONFIGURE_AVR_MINER.bat`; do not assume port numbers or Bluetooth addresses.

The GUI's initial extraction/startup is not hardware or mining verification. A `test_only` portable copy intentionally has blank COM endpoints and no credentials; follow the setup steps before expecting a BLE connection. A miner-thread-start line is not evidence that BLE requests/responses reached the pool. When the account monitor has no matching worker row, the metric cards show local AVR output explicitly labeled "not monitor-confirmed"; monitor-confirmed values remain separate.

See `setup\README_SETUP.md`, `setup\TROUBLESHOOTING.md`, and `THIRD_PARTY_NOTICES.md`. The executable is unsigned and may trigger SmartScreen. Review the bundled Python, firmware, AVR Miner, BLEPeripheral and com0com notices before redistribution.
