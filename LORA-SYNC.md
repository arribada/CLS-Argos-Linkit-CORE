# LoRa synchronisation Linkit ↔ Feather M0

Documentation of the changes made in the **LORA-sync** branch to couple a **Linkit Core rev 3.2** (nRF52840) with an **Adafruit Feather M0 RFM96** (LoRa 433 MHz SF12) over I2C and a GPIO wake line.

**Linkit firmware version:** `v3.4.6-lora-sync` (rebuild after every change)  
**DFU artefact:** `ports/nrf52840/build/CORE/LinkIt_CORE_board_dfu.zip`

To flash the Linkit, see [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md).

> **Important:** the Linkit and the transmitter Feather must be flashed **together** whenever the I2C/ACK protocol changes.

---

## Contents

1. [Context and goals](#1-context-and-goals)
2. [Architecture](#2-architecture)
3. [Wiring](#3-wiring)
4. [Firmware change history](#4-firmware-change-history)
5. [Current state — Linkit Core](#5-current-state--linkit-core)
6. [Current state — transmitter Feather](#6-current-state--transmitter-feather)
7. [Current state — LoRa receiver](#7-current-state--lora-receiver)
8. [Protocols and timeline](#8-protocols-and-timeline)
9. [Feather sleep and battery life](#9-feather-sleep-and-battery-life)
10. [Field tests](#10-field-tests)
11. [Improvement areas](#11-improvement-areas)
12. [Build and flash](#12-build-and-flash)
13. [Index of modified files](#13-index-of-modified-files)

---

## 1) Context and goals

Application: sea turtle tag with release, flotation and recovery at sea.

| Need | Chosen solution |
|---|---|
| Argos GPS tracking + short-range LoRa relay | The Linkit acquires GPS (~10 min); the Feather relays it over LoRa |
| Recovery at sea without a new GPS fix | LoRa ping **every 10 min** with the **last known position** |
| Feather battery life | MCU deep sleep + `rf95.sleep()` between transmissions |
| Start-up sync | The Feather waits for the **first I2C fix** before its normal cycle |
| No immersion sensor | GPS and Argos run continuously |
| Robustness | Extended I2C retries, two-way ACK, GPIO wake, Argos PA fallback |

---

## 2) Architecture

```
┌─────────────────────┐     I2C TWIM0 (J5)   ┌──────────────────────┐
│  Linkit Core 3.2    │  SDA P1.14 / SCL P1.13│  Feather M0 RFM96    │
│  (nRF52840)         │◄────────────────────►│  slave @ 0x42        │
│                     │                       │                      │
│  GPSService         │  Wake GPIO            │  LoraSender.ino      │
│  LoraBridgeService  │  J5 EXT1_GPIO3 ──────►│  pin 5 (WAKE_PIN)    │
│  (P1.01)            │  (HIGH = active)      │                      │
└─────────────────────┘                       └──────────┬───────────┘
                                                         │ LoRa 434 MHz SF12
                                                         ▼
                                              ┌──────────────────────┐
                                              │ LoraReceiver_piezo   │
                                              │ (TFT + piezo)        │
                                              └──────────────────────┘
```

**Data chain (current state):**

1. Linkit: GPS acquisition (~10 min) → `GNSS_SENSOR / SERVICE_LOG_UPDATED` event.
2. `LoraBridgeService`: the same 21-byte I2C frame is sent after **two consecutive Argos bursts**; ACK **`0x02`** is polled for each copy.
3. Feather: cache + flash → **immediate `[NEW]` LoRa TX** (token `N`) for each copy; ACK **`0x02`** as soon as the fix is received.
4. Between two Linkit fixes: **`[PING]`** LoRa pings (token `R`) every 10 min with the cached position.
5. Receiver: shows position, `[NEW]`/`[PING]`, fix age, transmitter battery voltage.

---

## 3) Wiring

### I2C (Linkit external bus = TWIM0, connector J5)

| Signal | Feather M0 | Linkit Core |
|---|---|---|
| SDA | pin 20 | J5 **EXT1_GPIO1** (nRF **P1.14**) |
| SCL | pin 21 | J5 **EXT1_GPIO2** (nRF **P1.13**) |
| GND | GND | Common GND |

> Pull-ups: the TWIM driver enables the nRF internal pull-ups (~13 kΩ) on
> SDA/SCL. If edges are too slow at 400 kHz (long wires), add
> 4.7 kΩ to 3V3 on each line.
>
> History: the Feather used to be on TWIM1 (P0.27/P0.15, MS5803 footprint),
> a bus shared with the Argos DAC MCP4716 and the BMX160 → moved to TWIM0
> to electrically isolate the Argos PA (I2C glitches / error_code=31).

### GPIO wake

| Signal | Linkit | Feather |
|---|---|---|
| Wake | J5 **EXT1_GPIO3** (nRF **P1.01**) | pin **5** (`WAKE_PIN`) |
| Idle | LOW | internal pull-down |
| Active | HIGH **just before the I2C transfer** (asserted by `LoraBridgeService`, no longer during the whole GPS acquisition) | leaves deep sleep, I2C active |

> `EXT1_GPIO3` was intended for an optional external LED on J5; it is reassigned to the LoRa wake line.

### I2C buses — reminder

| Bus | Pins | Usage |
|---|---|---|
| **TWIM0** | SCL P1.13, SDA P1.14 (J5 GPIO1/2) | **LoRa Feather `@ 0x42`** (+ external sensor footprints) |
| **TWIM1** | SCL P0.15, SDA P0.27 | MCP4716 (Argos PA), BMX160 — isolated from the Feather |

### LoRa

- Frequency: **434.0 MHz**
- Parameters: **SF12, BW 62.5 kHz, CR 4/8**, TX power 20 dBm

---

## 4) Firmware change history

Timeline of the changes on this branch (oldest to newest).

### Phase 1 — Initial LoRa bridge

| Component | Change |
|---|---|
| **Linkit BSP** | `LORA_WAKE_PIN` on GPIO3 (P1.01); TWIM0 re-enabled; GPIO1/2 removed from the GPIO enum |
| **Linkit** | New `lora_wake` + `LoraBridgeService` (I2C → Feather `@ 0x42`) |
| **Linkit GPS** | `lora_wake_assert()` at the start of each acquisition |
| **Feather** | I2C slave, 10 min ping, GPIO wake, native SAMD21 flash persistence |
| **Receiver** | `N`/`R` tokens, battery display, tolerant parsing |

Initial Linkit protocol: I2C success if the write succeeds (no strict ACK read).

### Phase 2 — I2C ACK protocol

| Component | Change |
|---|---|
| **Feather** | `requestEvent()` returns a 1-byte ACK (`0x01`/`0x02`/`0x03`) |
| **Linkit** | Retry write + read ACK; success if ACK ≥ `0x02` |
| **Feather** | All `Serial.print` calls removed (battery life) |

### Phase 3 — Argos robustness (MCP4716)

| Component | Change |
|---|---|
| **Linkit** | `artic_sat/pa_driver.cpp`: MCP4716 I2C retries (5 × 20 ms) |
| **Linkit** | Runtime fallback **MCP4716 → RFPA133** (GPIO) instead of `ErrorState` → board shutdown |
| **Linkit** | `PADriver::set_output_power()` catches residual exceptions |

**Context:** intermittent `NrfI2C::write(1,60,3)` / `error_code=31` error observed **before** the LoRa changes (logs `file.csv`, `file3.csv`). The MCP4716 stays on TWIM1; the fallback avoids the fatal shutdown, not the root cause of the I2C glitch.

### Phase 4 — LoRa / I2C synchronisation

Issue observed in testing (`file.csv`, 16/06): Linkit GPS + I2C OK, but the receiver often showed `[PING]` with a 20–30 min old fix.

| Component | Change |
|---|---|
| **Feather** | **Immediate `[NEW]` LoRa TX** in `processReceivedFrame()` (no longer via deferred `freshFixPending`) |
| **Feather** | `lastLoRaPingMs` resynced on each I2C fix |
| **Feather** | `loadFixFromFlash()`: `lastFixMillis = effectiveMillis()` (no longer `0` → absurd age at boot) |
| **Linkit** | I2C success **only if ACK = `0x03`** (LoRa TX finished) |
| **Linkit** | Smart polling: on ACK `0x02`, read again without rewriting the frame; rewrite only on ACK `0x01` |
| **Linkit** | Post-write delay raised to **100 ms** (SF12 ≈ 1–2 s of TX) |

**Both firmwares must be updated together** for phase 4.

### Phase 5 — Async robustness, battery life and reliable age

| Component | Change |
|---|---|
| **Linkit** | **Non-blocking** I2C transfer: `LoraBridgeService` posts `tx_step()` tasks to the `Scheduler` (1 attempt + reschedule) instead of a blocking loop → **Argos is no longer frozen** if the Feather is unreachable |
| **Linkit** | Smaller retry budget: `kMaxTxAttempts` 240 → **25** (≈15 s spread in the background), then a clean give-up |
| **Linkit** | `lora_wake_assert()` moved from GPS start to `start_tx()` (**just before the I2C transfer**) → the Feather is no longer kept awake during the whole GPS acquisition |
| **Linkit** | I2C frame: `altitude` field **reassigned to `gpsEpoch`** (UTC epoch of the fix); `0` if the time is unknown |
| **Feather** | ACK `0x03` **latched after `waitPacketSent()`** (fresh fix) and kept until the next frame (before: `0x03` during TX then back to `0x02` — inverted semantics) |
| **Feather** | Age computed from `gpsEpoch` + clock anchor; after a Feather reset, age is **`A-` (unknown)** until a new frame has re-anchored the clock |
| **Feather** | `WAKE_HOLD_MS` 120 s → **5 s** + immediate deep sleep once the `[NEW]` TX is done if `WAKE_PIN == LOW` |
| **Argos PA** | `mcp4716_i2c_write`: `catch (...)` (swallows any exception) + logged **RFPA133 fallback counter** (range loss diagnostics) |

**`error_code=31` audit:** every MCP4716 I2C access goes through `mcp4716_i2c_write` (which no longer throws) and the `MCP47X6` constructor is caught in `PADriver()`. No `I2C_COMMS_ERROR` can therefore propagate up to the `catch (ErrorCode)` in `main.cpp` (which used to trigger `ErrorState → OffState`). The `file3.csv` crash is attributed to a firmware older than phase 3.

**Both firmwares must be updated together** (frame and ACK semantics change).

### Phase 6 — I2C success on ACK `0x02` (`0x03` removed)

Analysis of `file4.csv` (~34 h, 17–18/06): requiring **`0x03`** caused useless retries on ACK **`0x02`** (fix already cached), ~4000 flash WARNs, **~44 Linkit WDT resets**, while the `[NEW]` LoRa messages were actually received.

| Component | Change |
|---|---|
| **Linkit** | I2C success if **ACK ≥ `0x02`** (fix cached on the Feather); `lora_wake_deassert()` on success |
| **Feather** | ACK **`0x03`** and the post-`waitPacketSent()` latch removed; **`0x01`/`0x02` only** protocol |
| **Feather** | Immediate deep sleep after the `[NEW]` TX if `WAKE_PIN == LOW` (unchanged) |

**Both firmwares must be updated together** (`0x03` criterion removed on the Linkit side).

### Phase 7 — LoRa link reliability (frames lost at the receiver)

Field observation (11/08): ages of **20–30 min** shown on the receiver while the Linkit log shows 100 % of fixes delivered over I2C (ACK `0x02`, attempt 1) every ~10 min. Conclusion: **LoRa frames are lost between the Feather and the receiver** (2–3 consecutive `[NEW]` missed). Two causes targeted:

| Component | Change | Cause addressed |
|---|---|---|
| **Receiver** | **NVIC** masking of the EIC (`NVIC_DisableIRQ(EIC_IRQn)`) around each TFT drawing slice (`serviceDisplay`) and the direct RSSI read (`checkRSSIContinuous`): the radio ISR (RxDone, which reads the FIFO over SPI) is deferred instead of corrupting the bus. ~~`SPI.usingInterrupt(pin)`~~ removed: depending on the SAMD core version it masks `(1 << pin)` instead of `(1 << EIC_line)` (pin 3 = EXTINT 9) → no protection at all, confirmed in testing (`rxBad` incremented, `rxGood=0`, `RSSI(pkt)=0`) | TFT/radio SPI contention → CRC errors |
| **Feather** | ~~Single retransmission of each `[NEW]` after 45 s~~ (removed in phase 8, replaced by Argos synchronisation on the Linkit side) | Occasional RF loss (~6 s on air per frame at SF12) |
| **Receiver** | **`Rej`** counter (`rf95.rxBad()`) shown next to `Pkt` on the TFT (red if > 0) | Field diagnostics without a serial cable |

Duty cycle (two copies per cycle): 2 frames × ~6 s per 10 min ≈ **2 %**, below the 10 % limit of the 433.05–434.79 MHz band.

**Interpreting the `Rej` counter:** if it rises when frames are lost → packets arrived but were corrupted (residual SPI contention or a very degraded signal); if it stays at 0 during a loss → the frame never reached the radio (range/obstacle, or TX missed on the Feather side).

**Argos interference (bench observation, evening of 11/08):** the Linkit transmits an Argos burst **~401 MHz / 350 mW every ~60 s** (`ArgosTxService::process_gnss_burst`). At short range, this burst blinds the LoRa receiver front-end (~1 s out of the ~6 s on air of an SF12 frame) → frame lost without RxDone (burst on the header) or rejected on CRC (burst during the packet). Since the GPS cycle (~600 s) is a multiple of the burst period (~60 s), the phase alignment persists for several cycles → grouped losses (which explains the 20–30 min gaps in the short-range field test). Confirmed on the bench: losses randomly on the 1st TX or on the retransmission, never both. → Fixed in phase 8 by synchronising on the Argos schedule.

### Phase 8 — Two LoRa TX synchronised on two Argos bursts

Constraints: no receiver→transmitter return channel and occasional CRC losses. Solution: **the Linkit chooses the transmission times**, since it knows its own Argos schedule, and requests two copies in two distinct quiet windows.

| Component | Change |
|---|---|
| **Linkit** | `LoraBridgeService::start_tx()` arms `kCopiesPerFrame = 2`. Each copy waits for a different **`ARGOS_TX` `SERVICE_INACTIVE`** before `launch_tx()` |
| **Linkit** | After the first copy's ACK, the same frame is queued again until the end of the next Argos burst |
| **Linkit** | `kArgosQuietTimeoutMs = 75 s` fallback applied to each copy separately: if Argos does not transmit, the copy is forced |
| **Linkit** | The wake GPIO is only asserted in `launch_tx()`: the Feather sleeps while waiting (≤ 60 s) |
| **Feather** | No local repeat timer: each I2C write immediately triggers a TX, and the Linkit orchestrates the two copies |

Latency: first copy ≤ ~60 s after the fix, second copy after the following burst (~60 s later). The displayed age stays exact thanks to `gpsEpoch`. The autonomous `R` pings remain unsynchronised.

**Both firmwares must be updated together** (otherwise: double transmission or unsynchronised transmission).

---

## 5) Current state — Linkit Core

### 5.1 BSP — `ports/nrf52840/bsp/gentracker_v1.0/`

| Item | Detail |
|---|---|
| `LORA_WAKE_PIN` | `GPIO_EXT1_GPIO3` (P1.01) |
| Wake at boot | LOW via `GPIOPins::initialise()` |
| TWIM0 | Enabled — LoRa Feather on J5 (P1.13/P1.14) |
| TWIM1 | MCP4716 + on-board sensors (isolated from the Feather) |

### 5.2 LoRa services

**`lora_wake.hpp` / `lora_wake.cpp`**

```cpp
void lora_wake_assert();    // GPIO HIGH
void lora_wake_deassert();  // GPIO LOW
```

**`gps_service.cpp`** — no longer asserts the wake line (moved to `LoraBridgeService`, phase 5).

**`lora_bridge_service.cpp`** — triggered on `GNSS_SENSOR / SERVICE_LOG_UPDATED`; `lora_wake_assert()` just before the I2C transfer, **non-blocking** transfer via the `Scheduler`.

| Parameter | Value |
|---|---|
| Bus / address | TWIM0 (J5 EXT1 GPIO1/2) / `0x42` |
| Frame | 21 bytes, header `0xAA` |
| Transfer | **non-blocking, no `delay` at all** (tasks posted to the `Scheduler`) |
| Max retries | **25** attempts × ~600 ms ≈ **15 s** (in the background) |
| 1st attempt delay | **150 ms** (lets the Feather leave deep sleep) |
| Post-write delay | **100 ms** (handled by the Scheduler, not by a `delay`) |
| **Success** | **ACK ≥ `0x02`** (fix cached) |

**Transfer sequence (asynchronous, two scheduled phases):**

1. `start_tx()`: builds the frame (with `gpsEpoch`), arms two copies and waits for the next end of an Argos burst.
2. `launch_tx()`: asserts the wake line, then posts `tx_step()` at +150 ms.
3. `tx_step()` (write phase): writes 21 bytes (if not written yet or ACK `0x01`), then **schedules** `tx_read_ack()` at +100 ms and returns — **no blocking `delay`**.
4. `tx_read_ack()` (read phase): reads the ACK. On **`0x02`** → `lora_wake_deassert()`, then queues the second copy until the next Argos burst.
5. Otherwise, if attempts remain → re-posts `tx_step()` at +500 ms; else this copy is abandoned, wake LOW, then waits for the next copy's window.

### 5.3 Argos PA driver — `artic_sat/pa_driver.cpp`

| Behaviour | Detail |
|---|---|
| Boot | Tries the MCP4716; if absent → permanent RFPA133 |
| Runtime | I2C retries on the MCP4716; failure → RFPA133 fallback **without shutting the board down** |
| Log | `WARN MCP47X6: I2C write failed…` / `RFPA133 fallback` |

PA gain may be **approximate** during a fallback (4 GPIO steps vs calibrated DAC).

### 5.4 I2C frame (21 bytes)

| Offset | Field | Type | Description |
|---|---|---|---|
| 0 | header | uint8 | `0xAA` |
| 1 | valid | uint8 | `1` = valid fix |
| 2–5 | lat | int32 | Degrees × 10⁷ |
| 6–9 | lon | int32 | Degrees × 10⁷ |
| 10–13 | gpsEpoch | uint32 | UTC epoch of the fix (s); `0` = time unknown |
| 14–17 | hAcc | uint32 | Horizontal accuracy, mm |
| 18 | numSV | uint8 | Satellites in view |
| 19 | fixType | uint8 | GNSS fix type |
| 20 | checksum | uint8 | XOR of bytes 0–18 |

---

## 6) Current state — transmitter Feather

**File:** `linkit-lora/LoraSender/LoraSender.ino`

### Behaviour

| Feature | Implementation |
|---|---|
| I2C slave | `@ 0x42`, 400 kHz |
| I2C fix received | Cache + flash + **immediate `transmitPosition(true)`** (token `N`) — two I2C writes per cycle, after two consecutive Argos bursts |
| Periodic ping | `LORA_PING_MS = 10 min` → `transmitPosition(false)` (token `R`) |
| Boot | Waits indefinitely for the first I2C fix |
| ACK | `0x01` ready / **`0x02` fix cached** (Linkit success criterion) |
| Age | Computed from `gpsEpoch` + clock anchor; **`A-` (unknown) after a reset** until a new I2C frame has re-anchored the clock |
| Flash | NVMCTRL @ `0x3DF00`, magic `GPS1`; `clockKnown = false` on load |
| Radio sleep | `rf95.sleep()` after each TX |
| MCU sleep | `LowPower.sleep()` between pings if wake is LOW |
| Stay awake | `WAKE_HOLD_MS = 5 s` + immediate deep sleep once the `[NEW]` TX is done if `WAKE_PIN == LOW` (see §9) |
| Serial | Disabled |

### `loop` (simplified)

1. `processReceivedFrame()` — may trigger a `[NEW]` TX + ACK `0x02`
2. If booted without a fix → I2C idle
3. If a ping is due → `[PING]` TX
4. If `!stayAwake` → deep sleep until the next ping (`msUntilNextPing()`)
5. Otherwise → `idleWithI2c()`

### LoRa message

```
#<count> N|R <lat>,<lon> SV<n> F<fix> A<age_s> <volt>
```

| Token | Meaning |
|---|---|
| **N** | New fix received over I2C (immediate TX) |
| **R** | Periodic ping with the cached position |
| **A** | Fix age in seconds, computed from `gpsEpoch` (`A-` if the clock is not anchored, e.g. after a Feather reset) |

### Arduino dependencies

- RadioHead (`RH_RF95`)
- Adafruit SleepyDog
- Arduino Low Power
- Board: **Adafruit Feather M0**

---

## 7) Current state — LoRa receiver

**File:** `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino`

**User interface (v2.2, in English)** — three labelled areas, top to bottom:

| Area | Content |
|---|---|
| Header | Title, `Pkt` / `Rej` (`rf95.rxBad()`, red if > 0) in size 2, frequency + modem config |
| Signal | RSSI / SNR (size 2), Best/Worst, trend symbol on the right |
| **LAST GPS FIX** | Coordinates in **size 3, black on a white band** (key information), `Age` (orange if > 600 s) + SV + fix type (size 2) |
| **LAST MSG** | `[NEW]` (green) / `[PING]` (yellow) type, `Rx … ago` (**red if > 660 s** = radio link lost, ping expected every 10 min) + TX battery (size 2) |
| Bottom of screen | Status (size 2: `SEARCHING…` / `MESSAGE RECEIVED` / `NO SIGNAL`), Live RSSI, RSSI graph |

No grey on black (unreadable): all secondary text is white, area labels are cyan.

The fix age and the last message age are refreshed every second. The distinction matters: an **old fix** with a **recent message** = the radio link is fine but the transmitter has no fresh fix; an **old message** = LoRa frames lost or transmitter silent.

**SPI anti-contention (phase 7):** NVIC masking of the EIC around each TFT slice (`serviceDisplay`) and the direct RSSI read — RadioHead's RxDone IRQ (which reads the radio FIFO in the ISR on the same SPI bus) is deferred by at most ~25 ms instead of corrupting the transfer; the DIO0 edge stays latched, no packet is lost. `SPI.usingInterrupt(pin)` does not work on this SAMD core (it masks the wrong EIC line).

---

## 8) Protocols and timeline

### I2C ACK

| Byte | Meaning on the Feather side |
|---|---|
| `0x01` | Ready, no cached fix |
| `0x02` | **Fix cached** (Linkit success criterion; `[NEW]` LoRa TX started in parallel) |

### Typical timeline (current firmware)

```
Linkit                          Feather
  │                               │
  ├─ … GPS acquisition …          │ deep sleep (~10 min)
  ├─ fix → start_tx (frame        │
  │   queued, Feather asleep)     │
  ├─ … Argos burst (~401 MHz) …   │
  ├─ end of burst (SERVICE_       │
  │   INACTIVE) → launch_tx       │
  ├─ lora_wake_assert ────────────►│ GPIO wake (HIGH)
  ├─ tx_step: write 21 bytes ────►│ receiveEvent → processReceivedFrame
  │   (non-blocking, +150 ms)     ├─ LoRa TX [NEW] (~1–2 s SF12)
  ├─ tx_read_ack: read ACK ◄───────┤ 0x02 (fix cached)
  │   (scheduled +100 ms / +500 ms)│
  ├─ ACK=0x02 → success           │
  ├─ lora_wake_deassert (LOW)     │
  │                               ├─ immediate deep sleep (WAKE LOW)*
  ├─ … next Argos burst …         │
  ├─ end of burst → copy 2        │
  ├─ wake + same I2C frame ──────►├─ second LoRa TX [NEW]
  ├─ ACK=0x02 then wake LOW       ├─ immediate deep sleep
  │                               ├─ [PING] if 10 min timer expired
  └─ next GPS cycle …             └─ GPIO wake → [NEW] …
```

\* See §9 — `WAKE_HOLD_MS` reduced to 5 s; immediate deep sleep once the `[NEW]` TX is done if `WAKE_PIN == LOW`.

---

## 9) Feather sleep and battery life

### Two sleep levels

| Level | Mechanism | When |
|---|---|---|
| **LoRa radio** | `rf95.sleep()` | After **every** TX |
| **MCU (deep sleep)** | `LowPower.sleep()` + `Wire.end()` | If wake is LOW and outside the `stayAwake` window |

### `stayAwake` conditions (no deep sleep)

- `WAKE_PIN == HIGH` (Linkit doing an I2C transfer)
- `millis() < awakeUntilMs` (**5 s** after a GPIO wake or an I2C reception)
- Booted, waiting for the first fix

### Role of the 5 s (`WAKE_HOLD_MS`)

Minimal **software** margin: covers the end of I2C processing + LoRa TX. After a `[NEW]` TX, if the Linkit has already released the GPIO (`WAKE_PIN == LOW`), the Feather sets `awakeUntilMs = millis()` and can **deep sleep immediately** (phase 5). Since the GPIO wake is now asserted just before the transfer (and no longer during the whole GPS acquisition), the Feather is no longer kept awake ~10 min per cycle → much better battery life.

### Between two GPS cycles (~10 min)

Typically: the Feather is in deep sleep; the Linkit asserts the wake line just before the transfer → `[NEW]` TX → wake LOW → **immediate deep sleep** until the `[PING]` or the next GPS wake. The LoRa radio is always asleep outside TX.

### Without the wake wire (robustness, §11)

If the GPIO wire is broken, the Feather still wakes up on its **ping timer** (`LowPower.sleep(sleepMs)`) and opens an I2C window of ~5 s (`enterDeepSleep` sets `awakeUntilMs = millis() + 5000`). A fix that coincides with this window is captured; otherwise the pings continue with the **last cached position**. On the Linkit side, since the transfer is non-blocking, a missed transfer never affects Argos.

---

## 10) Field tests

| File | Duration / context | Observations |
|---|---|---|
| `file2.csv` | ~55 h outdoors | I2C 100 % OK; GPS ~10 min; Argos ~1/min |
| `file.csv` (short) | Session 10/06 | LoRa + Argos OK for ~19 min, then MCP4716 error → shutdown (before the PA fallback) |
| `file3.csv` | 1st fix after flashing | LoRa I2C ACK `0x03` OK; MCP4716 error on the 1st Argos TX |
| `file.csv` (long) | 16/06, ~3 h | GPS + I2C OK every cycle; mix of ACK `0x02`/`0x03`; receiver showing stale `[PING]` **before** phase 4 |

**Post-phase-4 validation:** check on the receiver for `[NEW]` with **`A` ≈ 0–5 s** on every Linkit GPS cycle, and `[PING]` with an age ≤ ~10 min between two `[NEW]`.

---

## 11) Improvement areas

### High priority — battery life and synchronisation

| Item | Description | Benefit |
|---|---|---|
| ✅ **Sleep again after I2C success** | *(Done — phases 5–6)* `WAKE_HOLD_MS` 120 s → 5 s + immediate deep sleep once the `[NEW]` TX is done and `WAKE_PIN == LOW` | Significantly better Feather battery life |
| ✅ **Non-blocking I2C transfer** | *(Done — phase 5)* `tx_step()` posted to the Scheduler; Argos never frozen | Mission robustness (first Argos locations) |
| **Flash Linkit + Feather together** | After any protocol change | Consistent ACK `0x01`/`0x02` |

### Medium priority — robustness

| Item | Description | Benefit |
|---|---|---|
| ✅ **Feather on TWIM0 (J5 GPIO1/2)** | *(Done — `kI2cBus=0`, rewired SDA→EXT1_GPIO1, SCL→EXT1_GPIO2)* MCP4716 alone on TWIM1 | Electrical isolation of the Argos PA |
| **Diagnose the MCP4716** | Scope / I2C scan; correlation with Argos RF TX | Fewer RFPA133 fallbacks |
| **Align GPS and LoRa timers** | Resync ping on I2C fix (partly done) or ping derived from the GPS wake | Fewer `[PING]` with a high age |
| ✅ **Wake asserted just before the transfer** | *(Done — phase 5)* `lora_wake_assert()` in `start_tx()` (no longer at GPS start); `deassert` after ACK **`0x02`** | Feather battery life + shorter `WAKE_HOLD_MS` |
| ✅ **Reliable age after reset** | *(Done — phase 5)* `gpsEpoch` in the frame; `A-` until the clock is anchored | No misleading "fresh" position |

### Low priority — convenience and maintenance

| Item | Description | Benefit |
|---|---|---|
| **Optional serial log** | `#define DEBUG_SERIAL` for bench use | Debug without a permanent reflash |
| **Feather stats counter** | Store N/R TX counts and LoRa failures in flash | Post-mission diagnostics |
| **Receiver** | Show SNR + link quality per `[NEW]`/`[PING]` | Field radio validation |
| **`LORA-SYNC.md` doc** | Keep up to date at each phase (this document) | Traceability |

### Not retained / rejected

| Idea | Reason |
|---|---|
| Wake on GPIO1/GPIO2 (TWIM0) | Conflicts with the J5 sensor bus |
| Move the MCP4716 to TWIM0 | Impossible without a PCB change |
| `FlashStorage.h` (Zero core) | Not available on the Adafruit M0 core; native NVMCTRL flash used instead |

---

## 12) Build and flash

### Linkit Core

See [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md).

```powershell
docker build -t linkit-builder .
docker run --rm -v "${PWD}:/usr/src/app" -w /usr/src/app linkit-builder bash -lc `
  "mkdir -p ports/nrf52840/build/CORE && cd ports/nrf52840/build/CORE && `
   echo 'v3.4.6-lora-sync' > TAG_NAME && `
   cmake -DCMAKE_TOOLCHAIN_FILE=../../toolchain_arm_gcc_nrf52.cmake `
         -DDEBUG_LEVEL=4 -DBOARD=LINKIT -DCMAKE_BUILD_TYPE=Release -DMODEL=CORE ../.. && `
   make -j4"
```

Artefact: `ports/nrf52840/build/CORE/LinkIt_CORE_board_dfu.zip`

### Transmitter / receiver Feather

1. Arduino IDE → **Adafruit Feather M0**
2. Transmitter: `linkit-lora/LoraSender/LoraSender.ino`
3. Receiver: `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino`
4. Libraries: RadioHead, Adafruit SleepyDog, Arduino Low Power

---

## 13) Index of modified files

| File | Role |
|---|---|
| `ports/nrf52840/bsp/gentracker_v1.0/bsp.hpp` | `LORA_WAKE_PIN`, GPIO enum, I2C buses |
| `ports/nrf52840/bsp/gentracker_v1.0/bsp.cpp` | Wake GPIO init, TWIM0/1 |
| `ports/nrf52840/bsp/gentracker_v1.0/sdk_config.h` | `NRFX_TWIM0_ENABLED` |
| `ports/nrf52840/core/hardware/nrf_gpio.cpp` | Wake LOW at boot |
| `core/services/lora_wake.hpp` | Wake API |
| `ports/nrf52840/core/services/lora_wake.cpp` | Wake implementation |
| `core/services/gps_service.cpp` | Wake at GPS start |
| `core/services/lora_bridge_service.hpp/.cpp` | **Non-blocking** I2C bridge (Scheduler), `gpsEpoch`, wake just before the transfer, success on ACK **`0x02`** |
| `ports/nrf52840/core/hardware/artic_sat/pa_driver.cpp/.hpp` | MCP4716 → RFPA133 fallback (`catch (...)`, fallback counter) |
| `ports/nrf52840/main.cpp` | `LoraBridgeService` registration |
| `ports/nrf52840/CMakeLists.txt` | `lora_wake.cpp` source |
| `linkit-lora/LoraSender/LoraSender.ino` | Transmitter: I2C, LoRa, flash, sleep |
| `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino` | N/R display, battery, age |

---

*Last updated: June 2026 (phase 6) — CLS-Argos-Linkit-CORE-LORA-sync branch.*
