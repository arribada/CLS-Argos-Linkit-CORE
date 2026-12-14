// GPS LoRa Transmitter - I2C slave for Adafruit Feather M0 RFM96 LoRa 433 MHz
//
// Connections:
//   I2C (Linkit TWIM0 = external bus, connector J5):
//     SDA Feather pin 20 -> Linkit J5 EXT1_GPIO1 (nRF P1.14)
//     SCL Feather pin 21 -> Linkit J5 EXT1_GPIO2 (nRF P1.13)
//     Common GND
//     Pull-ups: internal nRF pull-ups (~13 kOhm) enabled by the TWIM driver; if
//     edges are too slow at 400 kHz (long wires), add 4.7 kOhm to 3V3.
//     (Previously TWIM1 P0.27/P0.15 via the MS5803 footprint: bus shared with
//      the Argos DAC MCP4716 -> moved to TWIM0 to isolate the Argos PA.)
//   GPIO wake (Linkit J5 EXT1_GPIO3 = nRF P1.01):
//     J5 EXT1_GPIO3 -> Feather pin 5 (WAKE_PIN)
//     Linkit idle: LOW, during an I2C transfer: HIGH
//
// Protocol:
//   - LoRa ping every LORA_PING_MS with the last position (token R)
//   - Token N sent immediately on each valid I2C fix. The Linkit presents the
//     same frame twice, after two consecutive Argos bursts: two LoRa TX
//     therefore go out in two distinct quiet windows to increase the
//     probability of reception (see LoraBridgeService).
//   - I2C read ACK: 0x00 frame rejected (size/header/checksum), 0x01 ready
//     with no cached fix, 0x02 frame accepted / fix cached (Linkit success).
//     The ACK is computed in the receive ISR on the frame just received:
//     0x02 guarantees that THIS frame was accepted.

#include <SPI.h>
#include <RH_RF95.h>
#include <Adafruit_SleepyDog.h>
#include <ArduinoLowPower.h>
#include <Wire.h>

// SAMD21 flash persistence (last GPS fix). No external library:
// FlashStorage.h = Arduino Zero core; FlashStorage_SAMD = khoih-prog fork for Adafruit M0.
#if defined(__SAMD21G18A__)
#define FLASH_PERSIST_ADDR  0x0003DF00UL  // last user flash row (8 KB bootloader @ 0x3E000)
#endif

#define RFM95_CS      8
#define RFM95_INT     3
#define RFM95_RST     4
#define RF95_FREQ     434.0
#define I2C_SLAVE_ADDR 0x42

// Hardware wake from the Linkit (J5 EXT1_GPIO3 / P1.01 -> pin 5)
#define WAKE_PIN      5

#define LOW_POWER_ENABLED true
#define LORA_SLEEP_ENABLED true
#define LED_MINIMAL_USAGE true

#define LORA_PING_MS       (10UL * 60UL * 1000UL)
#define WAKE_HOLD_MS       (5UL * 1000UL)
#define DEEP_SLEEP_ENABLED true
// Short slices: LowPower.sleep() updates the timer via an RTC alarm on each
// timeout; a single long 10 min sleep may not wake up correctly.
#define DEEP_SLEEP_CHUNK_MS (60UL * 1000UL)

#define I2C_ACK_BAD_FRAME  0x00
#define I2C_ACK_READY      0x01
#define I2C_ACK_FIX_CACHED 0x02

// Limit NVM wear (guaranteed endurance 25k cycles per row on SAMD21):
// at most one flash save per hour (the first fix after boot is always saved).
// A one-hour-old backup position is good enough for recovery.
#define FLASH_SAVE_MIN_INTERVAL_MS (60UL * 60UL * 1000UL)

struct __attribute__((packed)) LoRaGPSData {
    uint8_t  header;
    uint8_t  valid;
    int32_t  lat;
    int32_t  lon;
    uint32_t gpsEpoch;   // UTC epoch of the fix (s); 0 = time unknown on the Linkit side
    uint32_t hAcc;
    uint8_t  numSV;
    uint8_t  fixType;
    uint8_t  checksum;
};
static_assert(sizeof(LoRaGPSData) == 21, "LoRaGPSData size mismatch!");

struct PersistedGps {
    uint32_t magic;
    LoRaGPSData fix;
};
const uint32_t PERSIST_MAGIC = 0x47505331UL;

#if defined(__SAMD21G18A__)
// The structure must fit in a single NVM page (64 bytes) for a single WP.
static_assert(sizeof(PersistedGps) <= 64, "PersistedGps must fit in one NVM page");

static void flashPersistWrite(const PersistedGps* data) {
  const uint32_t addr = FLASH_PERSIST_ADDR;
  const uint32_t* src = reinterpret_cast<const uint32_t*>(data);
  volatile uint32_t* dst = reinterpret_cast<volatile uint32_t*>(addr);
  const uint32_t nWords = (sizeof(PersistedGps) + 3U) / 4U;

  noInterrupts();
  // Manual write is mandatory: with MANW=0 (default), the page buffer is only
  // committed when the LAST word of a page (16 words) is written, which never
  // happens here (7 words) -> without explicit PBC/WP, nothing is persisted.
  NVMCTRL->CTRLB.bit.MANW = 1;

  // Erase the row (256 bytes), ADDR in 16-bit units
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  NVMCTRL->ADDR.reg = addr / 2;
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_ER;
  while (!NVMCTRL->INTFLAG.bit.READY) {}

  // Clear the page buffer, then fill it (32-bit writes)
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_PBC;
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  for (uint32_t i = 0; i < nWords; i++) {
    dst[i] = src[i];
  }

  // Commit the page to flash
  NVMCTRL->ADDR.reg = addr / 2;
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_WP;
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  interrupts();
}

static void flashPersistRead(PersistedGps* out) {
  memcpy(out, reinterpret_cast<const void*>(FLASH_PERSIST_ADDR), sizeof(PersistedGps));
}
#endif

RH_RF95 rf95(RFM95_CS, RFM95_INT);

void receiveEvent(int numBytes);
void requestEvent();
void transmitPosition(bool freshFix);
void updateI2cAck();

volatile uint8_t  i2cRxBuf[sizeof(LoRaGPSData)];
volatile uint8_t  i2cRxLen = 0;
volatile bool     i2cFrameReady = false;

volatile LoRaGPSData lastFix;
volatile uint32_t    lastFixMillis = 0;
volatile bool        haveFix = false;

uint16_t packetCount = 0;
uint32_t elapsedSleepMs = 0;
uint32_t lastLoRaPingMs = 0;
uint32_t awakeUntilMs = 0;
bool     bootWaitingFix = true;
volatile bool inDeepSleep = false;
volatile bool deepSleepEndedByGpio = false;
volatile uint8_t i2cAckByte = I2C_ACK_READY;

// Clock anchor used to compute the fix age from the GPS epoch.
// clockKnown stays false after a reset (millis back to zero) until a new I2C
// frame has re-anchored the clock -> "unknown" age (A-).
uint32_t clockEpochAnchor = 0;
uint32_t millisAnchorForClock = 0;
bool     clockKnown = false;

// Deferred flash save (see serviceDeferredFlashSave): never while the Linkit
// is talking on I2C, and no more than once per hour.
bool     flashSavePending = false;
uint32_t flashSavePendingSinceMs = 0;
bool     flashSavedOnce = false;
uint32_t lastFlashSaveMs = 0;

uint32_t effectiveMillis() {
  return millis() + elapsedSleepMs;
}

void setupLoRaForMaxRange() {
  rf95.setFrequency(RF95_FREQ);
  rf95.setSignalBandwidth(62500);
  rf95.setCodingRate4(8);
  rf95.setSpreadingFactor(12);
  rf95.setTxPower(20, false);
}

void setLoRaSleepMode() {
  if (LOW_POWER_ENABLED && LORA_SLEEP_ENABLED) {
    rf95.sleep();
  }
}

void wakeUpLoRa() {
  if (LOW_POWER_ENABLED && LORA_SLEEP_ENABLED) {
    // Real warm-up: the SX127x oscillator only starts when LEAVING sleep mode,
    // and the FIFO is not accessible in sleep. A plain delay() with the radio
    // still asleep stabilises nothing; RadioHead (send()) switches to standby
    // and writes the FIFO without waiting. So we force standby here, then let
    // the oscillator/PLL settle before filling the FIFO.
    rf95.setModeIdle();
    delay(10);
  }
}

void initI2cSlave() {
  Wire.setClock(400000);
  Wire.begin(I2C_SLAVE_ADDR);
  Wire.onReceive(receiveEvent);
  Wire.onRequest(requestEvent);
}

void prepareForDeepSleep() {
  Watchdog.disable();
  setLoRaSleepMode();
  Wire.end();
}

void restoreAfterDeepSleep() {
  initI2cSlave();
  updateI2cAck();
  Watchdog.enable(16000);
}

uint8_t calculateChecksum(const volatile uint8_t* data, size_t len) {
  uint8_t checksum = 0;
  for (size_t i = 0; i < len; i++) {
    checksum ^= data[i];
  }
  return checksum;
}

bool verifyChecksum(const LoRaGPSData* data) {
  uint8_t computed = calculateChecksum(
    reinterpret_cast<const volatile uint8_t*>(data),
    sizeof(LoRaGPSData) - 1);
  return computed == data->checksum;
}

void saveFixToFlash() {
  PersistedGps p;
  p.magic = PERSIST_MAGIC;
  LoRaGPSData snap;
  noInterrupts();
  memcpy(&snap, (const void*)&lastFix, sizeof(LoRaGPSData));
  interrupts();
  p.fix = snap;
#if defined(__SAMD21G18A__)
  flashPersistWrite(&p);
#endif
}

void loadFixFromFlash() {
  PersistedGps p;
#if defined(__SAMD21G18A__)
  flashPersistRead(&p);
#else
  return;
#endif
  if (p.magic != PERSIST_MAGIC) {
    return;
  }
  if (!verifyChecksum(&p.fix) || p.fix.valid != 1) {
    return;
  }
  memcpy((void*)&lastFix, &p.fix, sizeof(LoRaGPSData));
  haveFix = true;
  // After a reset the current time is unknown (millis back to zero):
  // clockKnown stays false -> the age will be "A-" until the next I2C frame.
  lastFixMillis = effectiveMillis();
  clockKnown = false;
  // Avoid an immediate ping at boot with an already stale flash position.
  lastLoRaPingMs = effectiveMillis();
}

// Writes the fix to flash only once the Linkit has released the wake line:
// the NVM write (erase + write) disables interrupts for several ms, during
// which the I2C slave would stretch SCL -- and on the Linkit side the bus used
// to be shared with the Argos DAC MCP4716. Fallback: force after 30 s if the
// wake line stays high.
void serviceDeferredFlashSave() {
  if (!flashSavePending) {
    return;
  }
  if (digitalRead(WAKE_PIN) == HIGH &&
      (effectiveMillis() - flashSavePendingSinceMs) < 30000UL) {
    return;
  }
  saveFixToFlash();
  flashSavePending = false;
  flashSavedOnce = true;
  lastFlashSaveMs = effectiveMillis();
}

void wakeFromLinkit() {
  awakeUntilMs = millis() + WAKE_HOLD_MS;
}

void wakeIsr() {
  if (inDeepSleep) {
    deepSleepEndedByGpio = true;
  }
  wakeFromLinkit();
}

void receiveEvent(int numBytes) {
  wakeFromLinkit();
  uint8_t n = 0;
  while (Wire.available() && n < sizeof(i2cRxBuf)) {
    i2cRxBuf[n++] = (uint8_t)Wire.read();
  }
  while (Wire.available()) {
    (void)Wire.read();
  }
  i2cRxLen = n;
  i2cFrameReady = true;

  // Immediate ACK (the Linkit reads it ~100 ms after the write, often before
  // loop() has processed the frame) but based on the validity of the RECEIVED
  // frame: the 20-byte XOR checksum takes a few us, even in an ISR.
  // So 0x02 can no longer mean "an old fix exists in cache" while the fresh
  // frame has just been corrupted on the bus.
  bool frameOk = false;
  if (n == sizeof(LoRaGPSData) && i2cRxBuf[0] == 0xAA) {
    uint8_t cs = 0;
    for (uint8_t i = 0; i < sizeof(LoRaGPSData) - 1; i++) {
      cs ^= i2cRxBuf[i];
    }
    frameOk = (cs == i2cRxBuf[sizeof(LoRaGPSData) - 1]);
  }
  if (!frameOk) {
    i2cAckByte = I2C_ACK_BAD_FRAME;             // -> the Linkit retries
  } else if (i2cRxBuf[1] == 1) {
    i2cAckByte = I2C_ACK_FIX_CACHED;            // valid fix, cached by loop()
  } else {
    i2cAckByte = haveFix ? I2C_ACK_FIX_CACHED : I2C_ACK_READY;
  }
}

void requestEvent() {
  Wire.write(i2cAckByte);
}

// I2C state: 0x02 if a fix is cached, 0x01 otherwise (Linkit success criterion).
void updateI2cAck() {
  i2cAckByte = haveFix ? I2C_ACK_FIX_CACHED : I2C_ACK_READY;
}

void processReceivedFrame() {
  if (!i2cFrameReady) {
    return;
  }

  LoRaGPSData frame;
  uint8_t n;
  noInterrupts();
  n = i2cRxLen;
  memcpy(&frame, (const void*)i2cRxBuf, sizeof(LoRaGPSData));
  i2cFrameReady = false;
  interrupts();

  // The ACK has already been set in receiveEvent (0x00 if the frame was
  // rejected): do not overwrite it here, the Linkit may read it before loop() runs.
  if (n != sizeof(LoRaGPSData) || frame.header != 0xAA || !verifyChecksum(&frame)) {
    return;
  }

  if (frame.valid == 1) {
    noInterrupts();
    memcpy((void*)&lastFix, &frame, sizeof(LoRaGPSData));
    lastFixMillis = effectiveMillis();
    haveFix = true;
    interrupts();
    // Deferred flash save: the NVM write disables interrupts for several ms
    // (the I2C slave would stretch SCL in the middle of a Linkit exchange).
    // It is done by serviceDeferredFlashSave() once the wake line is released.
    if (!flashSavedOnce ||
        (effectiveMillis() - lastFlashSaveMs) >= FLASH_SAVE_MIN_INTERVAL_MS) {
      if (!flashSavePending) {
        flashSavePending = true;
        flashSavePendingSinceMs = effectiveMillis();
      }
    }
    if (bootWaitingFix) {
      bootWaitingFix = false;
    }
    // Re-anchor the clock on the fix epoch (if the Linkit knows the time).
    if (frame.gpsEpoch != 0) {
      clockEpochAnchor = frame.gpsEpoch;
      millisAnchorForClock = effectiveMillis();
      clockKnown = true;
    }
    // Resync the LoRa ping timer on each I2C fix.
    lastLoRaPingMs = effectiveMillis();
    // Immediate [NEW] LoRa TX (the Linkit succeeds on ACK 0x02, LoRa TX is independent).
    // The Linkit has already timed this moment right after an Argos burst.
    transmitPosition(true);
    return;
  }

  // valid==0: no GPS fix on the Linkit side. The frame then carries the
  // current Linkit RTC time in gpsEpoch -> re-anchor the clock on it to
  // compute a reliable fix age (independent of the Feather's sleep counter).
  // The cached fix (lastFix) is NOT touched, only the clock.
  if (frame.gpsEpoch != 0) {
    clockEpochAnchor = frame.gpsEpoch;
    millisAnchorForClock = effectiveMillis();
    clockKnown = true;
  }

  // Transmit over LoRa anyway:
  // - cached fix -> [PING] with the last known position
  // - no cache   -> explicit NOFIX
  if (haveFix) {
    transmitPosition(false);
  } else {
    transmitPosition(true);
  }
}

void formatCoord(int32_t v, char *out, size_t n) {
  long ip = (long)(v / 10000000L);
  long fp = (long)(v % 10000000L);
  if (fp < 0) fp = -fp;
  const char *sign = (v < 0 && ip == 0) ? "-" : "";
  snprintf(out, n, "%s%ld.%07ld", sign, ip, fp);
}

void transmitPosition(bool freshFix) {
  wakeUpLoRa();

  float voltage = analogRead(A7) * 3.3f / 1024.0f * 2.0f;

  LoRaGPSData snap;
  bool snapHaveFix;
  noInterrupts();
  memcpy(&snap, (const void*)&lastFix, sizeof(LoRaGPSData));
  snapHaveFix = haveFix;
  interrupts();

  char message[96];
  const char kind = freshFix ? 'N' : 'R';

  if (snapHaveFix) {
    // Age computed from the GPS epoch (robust to a Feather reset). If the
    // clock is not anchored (after a reset, waiting for a frame) -> "A-".
    char ageStr[16];
    if (clockKnown && snap.gpsEpoch != 0) {
      uint32_t nowEpoch = clockEpochAnchor + (effectiveMillis() - millisAnchorForClock) / 1000UL;
      uint32_t ageS = (nowEpoch >= snap.gpsEpoch) ? (nowEpoch - snap.gpsEpoch) : 0UL;
      snprintf(ageStr, sizeof(ageStr), "A%lu", (unsigned long)ageS);
    } else {
      strncpy(ageStr, "A-", sizeof(ageStr));
      ageStr[sizeof(ageStr) - 1] = '\0';
    }
    char latStr[16], lonStr[16];
    formatCoord(snap.lat, latStr, sizeof(latStr));
    formatCoord(snap.lon, lonStr, sizeof(lonStr));
    snprintf(message, sizeof(message),
             "#%u %c %s,%s SV%u F%u %s %.1f\n",
             packetCount, kind,
             latStr, lonStr,
             snap.numSV,
             snap.fixType,
             ageStr,
             voltage);
  } else {
    snprintf(message, sizeof(message),
             "#%u %c NOFIX A- %.1f\n",
             packetCount, kind, voltage);
  }

  Watchdog.disable();
  if (!LED_MINIMAL_USAGE) {
    digitalWrite(LED_BUILTIN, HIGH);
  }

  if (rf95.send((uint8_t *)message, strlen(message))) {
    (void)rf95.waitPacketSent(10000);
  }

  if (!LED_MINIMAL_USAGE) {
    digitalWrite(LED_BUILTIN, LOW);
  }
  Watchdog.enable(16000);

  packetCount++;
  lastLoRaPingMs = effectiveMillis();

  if (freshFix && digitalRead(WAKE_PIN) == LOW) {
    // Allow immediate deep sleep if the Linkit has already released the wake line.
    awakeUntilMs = millis();
  }

  setLoRaSleepMode();
}

void idleWithI2c() {
  if (LOW_POWER_ENABLED) {
    LowPower.idle(100);
  } else {
    delay(100);
  }
}

uint32_t msUntilNextPing() {
  // effectiveMillis() = millis() + credited sleep time. millis() alone is
  // frozen in standby: without this the ping never becomes "due" after a sleep
  // (hence no R ping when the Linkit has no fix to send).
  const uint32_t now = effectiveMillis();
  if (lastLoRaPingMs == 0) {
    return 0;
  }
  const uint32_t elapsed = now - lastLoRaPingMs;
  if (elapsed >= LORA_PING_MS) {
    return 0;
  }
  return LORA_PING_MS - elapsed;
}

void enterDeepSleep(uint32_t sleepMs) {
  if (!DEEP_SLEEP_ENABLED || sleepMs < 1000UL) {
    return;
  }
  const uint32_t thisSleep = (sleepMs > DEEP_SLEEP_CHUNK_MS) ? DEEP_SLEEP_CHUNK_MS : sleepMs;
  prepareForDeepSleep();
  const uint32_t msBeforeSleep = millis();
  deepSleepEndedByGpio = false;
  inDeepSleep = true;
  LowPower.attachInterruptWakeup(WAKE_PIN, wakeIsr, CHANGE);
  // Close the race window: if the Linkit raised the wake line between the
  // check in loop() and now, do not go to sleep with I2C disabled (Wire.end()),
  // otherwise it would exhaust its 15 s of retries during our 60 s slice.
  bool slept = false;
  if (!deepSleepEndedByGpio && digitalRead(WAKE_PIN) == LOW) {
    LowPower.sleep(thisSleep);
    slept = true;
  }
  inDeepSleep = false;

  const bool wokenByGpio = deepSleepEndedByGpio;
  deepSleepEndedByGpio = false;

  // millis() is frozen in standby: credit the full slice on an RTC timeout.
  // On a GPIO (Linkit) wake or a cancelled sleep, do not credit a whole slice
  // (avoids bursts of pings).
  const uint32_t msDelta = millis() - msBeforeSleep;
  if (wokenByGpio || !slept) {
    if (msDelta > 0) {
      elapsedSleepMs += msDelta;
    }
  } else {
    elapsedSleepMs += thisSleep;
  }

  restoreAfterDeepSleep();
  // Stay awake only if the Linkit woke us up (I2C exchange imminent). On a
  // plain RTC timeout, go back to sleep on the next loop() pass: the former
  // systematic 5 s hold cost ~8 % of awake time for nothing (5 s per 60 s slice).
  awakeUntilMs = (wokenByGpio || !slept) ? (millis() + WAKE_HOLD_MS) : millis();
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(WAKE_PIN, INPUT_PULLDOWN);
  attachInterrupt(digitalPinToInterrupt(WAKE_PIN), wakeIsr, RISING);

  initI2cSlave();
  loadFixFromFlash();
  updateI2cAck();

  Watchdog.enable(16000);

  pinMode(RFM95_RST, OUTPUT);
  digitalWrite(RFM95_RST, HIGH);
  delay(100);
  digitalWrite(RFM95_RST, LOW);
  delay(10);
  digitalWrite(RFM95_RST, HIGH);
  delay(10);

  if (!rf95.init()) {
    while (1) {
      delay(200);
    }
  }

  setupLoRaForMaxRange();

  for (int i = 0; i < 3; i++) {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(100);
    digitalWrite(LED_BUILTIN, LOW);
    delay(100);
  }
}

void loop() {
  Watchdog.reset();
  processReceivedFrame();
  serviceDeferredFlashSave();

  if (bootWaitingFix && !haveFix) {
    // Also sleep while waiting for the first fix: the Linkit raises the wake
    // line before each I2C transfer, so nothing can be missed in standby.
    // (Previously: LowPower.idle(100) looping forever -> excess consumption.)
    if (millis() >= awakeUntilMs && digitalRead(WAKE_PIN) == LOW) {
      enterDeepSleep(DEEP_SLEEP_CHUNK_MS);
    } else {
      idleWithI2c();
    }
    return;
  }

  const uint32_t now = millis();
  const bool stayAwake = (now < awakeUntilMs) || (digitalRead(WAKE_PIN) == HIGH);
  const bool pingDue = (msUntilNextPing() == 0);

  if (pingDue) {
    transmitPosition(false);
  }

  if (!stayAwake) {
    const uint32_t nextSleep = msUntilNextPing();
    if (nextSleep >= 1000UL) {
      enterDeepSleep(nextSleep);
      return;
    }
  }

  idleWithI2c();
}
