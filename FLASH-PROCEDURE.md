# Linkit Core firmware flashing procedure (Windows 11)

This procedure describes, end to end, how to build the firmware for the
**Linkit Core rev 3.2** board and flash it from a **Windows 11 Pro** PC, using
**Docker Desktop** for the build and **`nrfutil`** for USB DFU flashing.

It preserves the factory Argos calibration (unlike a full J-Link flash with
`nrfjprog --eraseall`).

---

## Contents

1. [Prerequisites](#1-prerequisites)
2. [Prepare the Windows environment](#2-prepare-the-windows-environment)
3. [Build the Docker build image](#3-build-the-docker-build-image)
4. [Build the firmware](#4-build-the-firmware)
5. [Put the board in DFU mode](#5-put-the-board-in-dfu-mode)
6. [Flash the board](#6-flash-the-board)
7. [Check that the firmware has started](#7-check-that-the-firmware-has-started)
8. [Troubleshooting](#8-troubleshooting)
9. [Appendix: other flashing methods](#9-appendix-other-flashing-methods)

---

## 1) Prerequisites

| Hardware / software | Detail |
|---|---|
| Linkit Core board | rev 3.2 (`CORE` model) |
| Micro-USB cable | good quality, **not a charge-only cable** |
| PC | Windows 11 Pro |
| Docker Desktop | Linux containers mode, WSL2 enabled |
| Python 3.10+ | for `nrfutil` |
| nRF Command Line Tools | Windows version, for the Segger J-Link drivers and the Nordic COM port |
| `nrfutil` (Python, v5.x or v6.x **legacy**) | **NOT** the new v7+, which has a different CLI |

> ⚠️ **Never** run `nrfjprog -f nrf52 --eraseall` on a factory-calibrated
> board unless absolutely necessary: it erases the Argos calibration, which
> then has to be redone from scratch (VNA / spectrogram bench + CLS script).

---

## 2) Prepare the Windows environment

### 2.1 Install Python and `nrfutil`

```powershell
winget install -e --id Python.Python.3.11
py -3 -m pip install --upgrade pip
py -3 -m pip install "nrfutil<7"
```

Check:

```powershell
nrfutil version
```

It must show a `5.x` or `6.x` version.

### 2.2 Install the nRF Command Line Tools (for the Nordic USB drivers)

Download and install the latest Windows version from
[nordicsemi.com](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download).

These tools also install the Segger J-Link drivers, which are required for the
Nordic COM port to show up correctly when the board enters DFU.

### 2.3 Check that Docker is running

```powershell
docker --version
docker info --format "{{.OSType}} / {{.OperatingSystem}}"
```

It must show `linux / Docker Desktop`.

---

## 3) Build the Docker build image

The `Dockerfile` at the root of the repository sets up the toolchain:
`gcc-arm-none-eabi 10-2020-q4`, `cmake/ninja`, `mergehex` (via nRF Command Line
Tools 10.24.2), legacy `nrfutil 6.1.7`.

At the root of the repository, in PowerShell:

```powershell
docker build -t linkit-builder .
```

Allow 5-10 min the first time (download of the ARM compiler ~600 MB and of the
nRF tools ~150 MB). After that, Docker uses its cache and the step is
immediate.

Quick check of the image:

```powershell
docker run --rm linkit-builder bash -lc "mergehex --version; nrfutil version; arm-none-eabi-gcc --version | head -1"
```

Expected:

```
mergehex 10.24.2
nrfutil version 6.1.7
arm-none-eabi-gcc (GNU Arm Embedded Toolchain 10-2020-q4-major) 10.2.1
```

---

## 4) Build the firmware

### 4.1 Start an interactive container

From the root of the repository:

```powershell
docker run --rm -it -v "${PWD}:/usr/src/app" -w /usr/src/app linkit-builder bash
```

Everything below happens **in the container shell**.

### 4.2 Build the secure bootloader

```bash
cd ports/nrf52840/bootloader/gentracker_secure_bootloader/gentracker_v1.0/armgcc
make mergehex
cd /usr/src/app
```

### 4.3 Build the application

```bash
mkdir -p ports/nrf52840/build/CORE
cd ports/nrf52840/build/CORE

# Version tag - shows up as FW_APP_VERSION in the parameters read by pylinkit
echo "v3.4.6-local" > TAG_NAME

cmake -DCMAKE_TOOLCHAIN_FILE=../../toolchain_arm_gcc_nrf52.cmake \
      -DDEBUG_LEVEL=4 \
      -DBOARD=LINKIT \
      -DCMAKE_BUILD_TYPE=Release \
      -DMODEL=CORE \
      ../..

make -j 4
```

The `cmake` options select the board variant:

| Option | Linkit Core (rev 3.x) | Linkit Underwater | Linkit Surfacebox | Horizon V4 |
|---|---|---|---|---|
| `BOARD` | `LINKIT` | `LINKIT` | `LINKIT` | `HORIZON` |
| `MODEL` | `CORE` | `UW` | `SB` | `CORE` |

### 4.4 (Optional) Generate the full hex for J-Link

Useful if you also want to be able to reflash with a Segger J-Link probe:

```bash
nrfutil settings generate \
  --family NRF52840 \
  --application LinkIt_CORE_board.hex \
  --application-version 0 \
  --bootloader-version 1 \
  --bl-settings-version 2 \
  --app-boot-validation VALIDATE_ECDSA_P256_SHA256 \
  --sd-boot-validation VALIDATE_ECDSA_P256_SHA256 \
  --softdevice ../../drivers/nRF5_SDK_17.0.2/components/softdevice/s140/hex/s140_nrf52_7.2.0_softdevice.hex \
  --key-file ../../nrfutil_pkg_key.pem \
  settings.hex

mergehex -m ../../bootloader/gentracker_secure_bootloader/gentracker_v1.0/armgcc/_build/cls_bootloader_v1_linkit_merged.hex LinkIt_CORE_board.hex -o m1.hex
mergehex -m m1.hex settings.hex -o LinkIt_CORE_board_merged.hex
rm -f m1.hex settings.hex
```

### 4.5 Leave the container

```bash
exit
```

The artefacts are available on the Windows side in:

```
ports\nrf52840\build\CORE\
├── LinkIt_CORE_board.hex          (application-only hex)
├── LinkIt_CORE_board.elf          (debug, useful with gdb / addr2line)
├── LinkIt_CORE_board.img          (OTA firmware image over BLE - pylinkit)
├── LinkIt_CORE_board_dfu.zip      (USB DFU package - what we flash)
└── LinkIt_CORE_board_merged.hex   (all-in-one hex, J-Link)
```

The file we need for USB flashing is `LinkIt_CORE_board_dfu.zip`
(typically ~500-600 KB).

### 4.6 Quick check of the DFU package

```powershell
Add-Type -AssemblyName System.IO.Compression.FileSystem
$z = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path .\ports\nrf52840\build\CORE\LinkIt_CORE_board_dfu.zip))
$z.Entries | Select-Object FullName, Length
$z.Dispose()
```

It must list `manifest.json` + one `*.bin` + one `*.dat`. If `manifest.json` is
missing, it is not a DFU package (probably a source code archive).

---

## 5) Put the board in DFU mode

1. Power the board (USB or a 4.2 V battery connected to J1).
2. **Hold SW1 (RESET)** down.
3. At the same time, **short DBG ↔ GND** on connector J4 (a plain wire or an
   alligator clip is enough).
4. **Release SW1**.
5. The STATUS LED must turn **SOLID GREEN**: the board is in the DFU bootloader.
6. In the Windows **Device Manager** → **Ports (COM & LPT)**, a new device
   appears:

   ```
   nRF52 SDFU USB (COMx)
   ```

   or, depending on the installed driver:

   ```
   Nordic Semiconductor ASA (VID 1915 PID 521F)
   ```

   Note the `COMx` number.

---

## 6) Flash the board

From PowerShell, at the root of the repository, replacing `COMx` with the port
noted in the previous step:

```powershell
nrfutil dfu usb-serial -p COMx -pkg .\ports\nrf52840\build\CORE\LinkIt_CORE_board_dfu.zip
```

The transfer takes 10-20 s; a progress bar reaches 100 %, then the board
**restarts automatically** on the new application.

> ⚠️ Important: **never** unzip the package. `nrfutil` extracts it itself into
> `%TEMP%\nrf_dfu_*`; passing it a folder or a bare `.bin` file will not work.

---

## 7) Check that the firmware has started

### From the LEDs

| Stage | STATUS LED |
|---|---|
| u-boot + flash | solid WHITE |
| Application boot | blinking WHITE |
| Pre-Operational (5 s) | blinking GREEN (nominal battery) or YELLOW (low battery) |
| Operational | depends on `LED_MODE` |

### From the UART trace

On J4, connect a 3.3 V FTDI (DBG → RX, GND → GND), settings **`460800 8N1`**
with no flow control. In PuTTY (*Serial* mode) you should see:

```
[TRACE] Timer...
[TRACE] RGB LED...
...
[INFO]  Firmware Version: v3.4.6-local-...
```

The `Firmware Version` line reflects the content of `TAG_NAME` set in step
4.3: it is the definitive confirmation that your build is the one running on
the board.

### From BLE / pylinkit

```powershell
py -3 -m pip install pylinkit
pylinkit --scan
pylinkit --device xx:xx:xx:xx:xx:xx --parmr params.txt
```

Look in `params.txt` for:

```
FW_APP_VERSION = v3.4.6-local-...
HW_VERSION     = LinkIt V3
```

---

## 8) Troubleshooting

### `FileNotFoundError: ... manifest.json` when flashing

The zip you pointed to is not a DFU package. Typical case: the **Source code**
archive of a GitHub release was downloaded (named like `CLS-Argos-Linkit-CORE-X.Y.Z.zip`)
instead of the `LinkIt_CORE_board_dfu-X.Y.Z.zip` asset. Use the artefact
produced by the build (step 4) or download the release **asset**, not the
**source code**.

### The Docker build fails on `nRF-Command-Line-Tools_10_13_0`

Nordic moved/removed this old URL. The repository `Dockerfile` has been
updated to use the official `10.24.2` `.deb`. If you start from an older
`Dockerfile`, update the corresponding layer.

### `nrfutil` invalid command (`dfu usb-serial` unknown)

You have probably installed `nrfutil` **v7+**, a Rust binary with a very
different CLI. Uninstall it and reinstall the legacy version:

```powershell
py -3 -m pip uninstall -y nrfutil
py -3 -m pip install "nrfutil<7"
```

### No COM port in DFU mode

- Redo the RESET + DBG/GND sequence; it sometimes takes two attempts.
- Check that the **nRF Command Line Tools** are installed (the Segger drivers
  come with them): Device Manager → check that no device shows an exclamation
  mark.
- Plug directly into a USB port of the PC, **not** a passive hub.

### `Blinking red LED` after flashing

Typical application error: the format of the parameter file or of the logs on
the QSPI flash is no longer compatible with the new firmware version. Do a
**factory reset**:

1. Put the board in Configuration State (magnet on the reed switch for 3 s →
   BLUE LED).
2. `pylinkit --device xx:xx:xx:xx:xx:xx --factw`.

### Builds that do not reflect my code changes

The CMake cache may hold absolute paths. If you change machines or clean the
repository, delete the `ports/nrf52840/build/CORE` folder and rerun the full
`cmake … && make -j 4` sequence.

### `bad interpreter: No such file or directory` error on a `.sh` script

CRLF (Windows) line endings. In the container:

```bash
apt-get install -y dos2unix
find ports/nrf52840 -name "*.sh" -exec dos2unix {} \;
```

---

## 9) Appendix: other flashing methods

### A. Full J-Link flash (initial / bootloader repair)

⚠️ **Erases the Argos calibration.** Only use on a blank or damaged board.

Prerequisites: Segger J-Link probe + Tag-Connect adapter on J3 + nRF Command
Line Tools installed on Windows.

```powershell
nrfjprog -f nrf52 --eraseall
nrfjprog -f nrf52 --program .\ports\nrf52840\build\CORE\LinkIt_CORE_board_merged.hex --sectoranduicrerase
nrfjprog -f nrf52 --reset
```

### B. BLE OTA

Prerequisites: board already programmed, BLE active (Configuration State or
Operational depending on settings), `.img` file.

```powershell
pylinkit --device xx:xx:xx:xx:xx:xx --fw .\ports\nrf52840\build\CORE\LinkIt_CORE_board.img
```

Takes ~4-5 min for a ~400 KB image. **A hardware reset is required after the
transfer** to activate the new image (`pylinkit --rstbw`).

### C. Converting a board Horizon ↔ Linkit

The QSPI may contain incompatible leftovers. Full erase via the `qspi.ini`
script (J-Link required):

```powershell
nrfjprog -f nrf52 --eraseall
nrfjprog --qspiini ports\nrf52840\qspi.ini --qspieraseall
nrfjprog -f nrf52 --program <bootloader>.hex --sectoranduicrerase
nrfjprog -f nrf52 --reset
```

---

## References

- [Wiki - User guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/3-%E2%80%90-User-guide)
- [Wiki - Programmer guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/4-%E2%80%90-Programmer-guide-%F0%9F%9A%A7)
- [`Dockerfile`](./Dockerfile) — reproducible toolchain
- [`Jenkinsfile`](./Jenkinsfile) — reference build sequence (CI)
- [nRF Command Line Tools (download)](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download)
