# Flashing the Linkit Core firmware — user guide (USB DFU)

This document is for people who receive an **already built firmware** as a ZIP archive, without access to the source repository or to Docker.

The method described here updates **only the application** through the USB DFU bootloader. It **preserves the factory Argos calibration** (unlike a full J-Link flash with `nrfjprog --eraseall`).

> To build the firmware yourself (developers), see [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md).

---

## Contents

1. [What you should receive](#1-what-you-should-receive)
2. [Required hardware](#2-required-hardware)
3. [Prepare the computer](#3-prepare-the-computer)
   - [Windows](#31-windows)
   - [macOS](#32-macos)
4. [Check the DFU package](#4-check-the-dfu-package)
5. [Put the board in DFU mode](#5-put-the-board-in-dfu-mode)
6. [Find the serial port](#6-find-the-serial-port)
7. [Flash the firmware](#7-flash-the-firmware)
8. [Check the start-up](#8-check-the-start-up)
9. [Troubleshooting](#9-troubleshooting)
10. [Important warnings](#10-important-warnings)

---

## 1) What you should receive

You need **a single ZIP file**: the **Nordic DFU package**, not the "source code" archive of a GitHub release.

| File type | Example name | Use |
|---|---|---|
| **DFU package (use this one)** | `LinkIt_CORE_board_dfu-v3.4.6.zip` | USB DFU flashing |
| Source archive (do not use for flashing) | `CLS-Argos-Linkit-CORE-3.4.6.zip` | Source code only |

Depending on the board model, the file name may vary:

| Model | Typical DFU file |
|---|---|
| Linkit Core | `LinkIt_CORE_board_dfu-<version>.zip` |
| Linkit Underwater | `LinkIt_UW_board_dfu-<version>.zip` |
| Linkit Surfacebox | `LinkIt_SB_board_dfu-<version>.zip` |
| Horizon (Linkit firmware) | `LinkIt_HORIZON_board_dfu-<version>.zip` |

Expected size: about **500–600 KB**. If the ZIP is tens of MB, it is probably not the right file.

> **Do not unzip** the ZIP before flashing. The `nrfutil` tool reads the package as is; extracting the `.bin` / `.dat` files by hand will not work.

---

## 2) Required hardware

| Item | Detail |
|---|---|
| Board | **Linkit Core** rev 3.2 (or a compatible model specified by your supplier) |
| Cable | Micro-USB **data** cable (not a charge-only cable) |
| PC | Windows 10/11 **or** macOS 11+ (Intel or Apple Silicon) |
| Software tool | `nrfutil` version **5.x or 6.x** (*legacy* branch, see below) |

Optional, for checking:

- 3.3 V USB-serial adapter (FTDI) to read the traces on connector J4
- Smartphone + GenTracker app, or the [PyLinkit](https://github.com/arribada/CLS-Argos-Linkit-pylinkit) tool to read the firmware version over BLE

---

## 3) Prepare the computer

### 3.1 Windows

#### Python and `nrfutil` (legacy)

Open **PowerShell**:

```powershell
winget install -e --id Python.Python.3.11
py -3 -m pip install --upgrade pip
py -3 -m pip install "nrfutil<7"
```

Check:

```powershell
nrfutil version
```

The version shown must be **5.x** or **6.x**. If the `nrfutil dfu usb-serial` command is unknown, you have probably installed `nrfutil` v7+ — see [§9 Troubleshooting](#9-troubleshooting).

#### Nordic USB drivers (recommended)

Install the **nRF Command Line Tools** for Windows from the Nordic page:

[nRF Command Line Tools — Download](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download)

They provide the drivers needed for the **`nRF52 SDFU USB (COMx)`** port to show up correctly in DFU mode.

---

### 3.2 macOS

macOS handles the USB CDC interface natively; **no separate Nordic driver is usually needed** for USB DFU.

#### Python and `nrfutil` (legacy)

Open **Terminal**:

```bash
# If Python 3 is not installed: install it from https://www.python.org/downloads/
# or with Homebrew: brew install python@3.11

python3 -m pip install --upgrade pip
python3 -m pip install "nrfutil<7"
```

Check:

```bash
nrfutil version
```

The version must be **5.x** or **6.x**.

> Prefer `python3 -m pip` over an `nrfutil` binary downloaded at random from the Internet: versions packaged outside pip may be blocked by Gatekeeper or be incompatible with your macOS.

---

## 4) Check the DFU package

Before connecting the board, confirm that the ZIP really is a Nordic DFU package.

### Windows (PowerShell)

Adjust the path to your file:

```powershell
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = "C:\path\to\LinkIt_CORE_board_dfu-v3.4.6.zip"
$z = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path $zip))
$z.Entries | Select-Object FullName, Length
$z.Dispose()
```

### macOS (Terminal)

```bash
unzip -l ~/Downloads/LinkIt_CORE_board_dfu-v3.4.6.zip
```

### Expected content

The ZIP must contain at least:

- `manifest.json`
- one `*.bin` file
- one `*.dat` file

If `manifest.json` is missing, the file is **not** a valid DFU package.

---

## 5) Put the board in DFU mode

Same procedure on Windows and macOS:

1. Power the board (USB or a 4.2 V battery on J1).
2. **Hold SW1 (RESET)** down.
3. At the same time, **connect DBG to GND** on connector J4 (jumper wire or clip).
4. **Release SW1**.
5. The **STATUS** LED must turn **SOLID GREEN**: the board is in the DFU bootloader.

If the LED does not turn solid green, repeat the sequence (a second attempt is sometimes needed). Plug the USB cable **directly** into the PC, not through an unpowered passive hub.

---

## 6) Find the serial port

The board must stay in DFU mode (solid green LED) during the whole operation.

### Windows

1. Open **Device Manager**.
2. **Ports (COM & LPT)** section.
3. Look for a device such as:
   - `nRF52 SDFU USB (COMx)`, or
   - `Nordic Semiconductor ASA` (VID `1915`, PID `521F`)
4. Note the number, for example **`COM7`**.

### macOS

In Terminal:

```bash
ls /dev/tty.usbmodem*
```

Example result: `/dev/tty.usbmodem146301`

Use the **full** path returned by this command (it changes with the machine and the USB port).

---

## 7) Flash the firmware

Go to the folder containing the ZIP, or give the full path to the `.zip` file.

### Windows (PowerShell)

Replace `COMx` with your port and adjust the ZIP name:

```powershell
nrfutil dfu usb-serial -p COM7 -pkg .\LinkIt_CORE_board_dfu-v3.4.6.zip
```

### macOS (Terminal)

Replace the port and the ZIP path:

```bash
nrfutil dfu usb-serial -p /dev/tty.usbmodem146301 -pkg ~/Downloads/LinkIt_CORE_board_dfu-v3.4.6.zip
```

### What happens

- The transfer takes about **10 to 20 seconds**.
- A progress bar reaches **100 %**.
- The board **restarts automatically** on the new application.
- Do not unplug the cable during the transfer.

---

## 8) Check the start-up

### LED indicators (STATUS)

| Stage | Typical behaviour |
|---|---|
| Bootloader / flash | solid WHITE |
| Application start-up | blinking WHITE |
| Pre-Operational (~5 s) | blinking GREEN (battery OK) or YELLOW (low battery) |
| Operational | Depends on the configuration (`LED_MODE`) |

### Serial trace (optional)

On J4: 3.3 V FTDI adapter — **DBG → RX**, **GND → GND**.

| Setting | Value |
|---|---|
| Baud rate | 460800 |
| Format | 8N1 |
| Flow control | disabled |

On Windows: PuTTY in *Serial* mode. On macOS: `screen`, CoolTerm, or equivalent.

You should see a line such as:

```
[INFO]  Firmware Version: v3.4.x-...
```

### Over BLE / PyLinkit (optional)

```bash
# macOS / Windows (after pip install pylinkit)
pylinkit --scan
pylinkit --device xx:xx:xx:xx:xx:xx --parmr params.txt
```

In `params.txt`, check:

```
FW_APP_VERSION = v3.4.x-...
HW_VERSION     = LinkIt V3
```

---

## 9) Troubleshooting

### `FileNotFoundError: ... manifest.json`

The file you pointed to is not a DFU package. Use the `LinkIt_*_board_dfu-<version>.zip` asset, not the repository source archive.

### `nrfutil`: unknown `dfu usb-serial` command

Version **7+** installed (different CLI). Reinstall the legacy branch:

**Windows:**

```powershell
py -3 -m pip uninstall -y nrfutil
py -3 -m pip install "nrfutil<7"
```

**macOS:**

```bash
python3 -m pip uninstall -y nrfutil
python3 -m pip install "nrfutil<7"
```

### Serial port not found

- Redo the RESET + DBG/GND sequence (§5).
- **Windows**: check that the nRF Command Line Tools are installed; no device with an exclamation mark in Device Manager.
- **macOS**: `ls /dev/tty.usbmodem*` with the board in DFU; try another USB port.
- Close any software holding the port (serial monitor, PuTTY, etc.).

### Blinking red LED after flashing

Often a compatibility issue with the parameters / logs stored in the QSPI flash. Factory reset:

1. Switch to Configuration State (magnet on the reed switch for ~3 s → BLUE LED).
2. `pylinkit --device xx:xx:xx:xx:xx:xx --factw`

### Transfer fails halfway

- Poor-quality or too long USB cable.
- Unpowered USB hub: plug directly into the PC.
- Restart the flash from DFU mode (§5).

---

## 10) Important warnings

| Do | Don't |
|---|---|
| Flash with the supplied `*_dfu*.zip` package | Unzip the ZIP and flash a bare `.bin` |
| Keep the factory calibration | Run `nrfjprog --eraseall` unless absolutely necessary |
| Use the ZIP for the **right model** (CORE / UW / SB) | Flash a UW firmware onto a CORE board |

For a damaged or blank board that needs a full reprogramming (bootloader + softdevice), the J-Link procedure described in [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md) (appendix) applies — it **erases the Argos calibration**.

---

## References

- Linkit user guide (wiki): [User guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/3-%E2%80%90-User-guide)
- Developer procedure (build + advanced flashing): [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md)
- [nRF Command Line Tools](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download) (Windows)
- [PyLinkit](https://github.com/arribada/CLS-Argos-Linkit-pylinkit)
- Forum: [Linkit Core](https://forum.arribada.org/c/linkit-core/8)
