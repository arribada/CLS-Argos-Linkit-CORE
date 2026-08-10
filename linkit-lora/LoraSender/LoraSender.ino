// GPS LoRa Transmitter - Esclave I2C pour Adafruit Feather M0 RFM96 LoRa 433 MHz
//
// Connexions :
//   I2C (Linkit TWIM1 / empreinte MS5803) :
//     SDA Feather pin 20 -> Linkit P0.27
//     SCL Feather pin 21 -> Linkit P0.15
//     GND commun
//   Réveil GPIO (Linkit J5 EXT1_GPIO3 = nRF P1.01) :
//     J5 EXT1_GPIO3 -> Feather pin 5 (WAKE_PIN)
//     Linkit au repos : LOW, pendant acquisition GPS : HIGH
//
// Protocole :
//   - Ping LoRa toutes les LORA_PING_MS avec dernière position (token R)
//   - Token N émis immédiatement à chaque fix I2C valide
//   - ACK I2C read : 0x01 prêt, 0x02 fix en cache (succès Linkit)

#include <SPI.h>
#include <RH_RF95.h>
#include <Adafruit_SleepyDog.h>
#include <ArduinoLowPower.h>
#include <Wire.h>

// Persistance flash SAMD21 (dernier fix GPS). Pas de lib externe :
// FlashStorage.h = core Arduino Zero ; FlashStorage_SAMD = fork khoih-prog pour Adafruit M0.
#if defined(__SAMD21G18A__)
#define FLASH_PERSIST_ADDR  0x0003DF00UL  // dernière rangée user flash (8 Ko bootloader @ 0x3E000)
#endif

#define RFM95_CS      8
#define RFM95_INT     3
#define RFM95_RST     4
#define RF95_FREQ     434.0
#define I2C_SLAVE_ADDR 0x42

// Réveil matériel depuis le Linkit (J5 EXT1_GPIO3 / P1.01 -> pin 5)
#define WAKE_PIN      5

#define LOW_POWER_ENABLED true
#define LORA_SLEEP_ENABLED true
#define LED_MINIMAL_USAGE true

#define LORA_PING_MS       (10UL * 60UL * 1000UL)
#define WAKE_HOLD_MS       (5UL * 1000UL)
#define DEEP_SLEEP_ENABLED true
// Tranches courtes : LowPower.sleep() met a jour le timer via alarme RTC a chaque
// timeout ; une seule longue veille de 10 min peut ne pas reveiller correctement.
#define DEEP_SLEEP_CHUNK_MS (60UL * 1000UL)

#define I2C_ACK_READY      0x01
#define I2C_ACK_FIX_CACHED 0x02

struct __attribute__((packed)) LoRaGPSData {
    uint8_t  header;
    uint8_t  valid;
    int32_t  lat;
    int32_t  lon;
    uint32_t gpsEpoch;   // epoch UTC du fix (s) ; 0 = temps inconnu cote Linkit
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
static void flashPersistWrite(const PersistedGps* data) {
  const uint32_t addr = FLASH_PERSIST_ADDR;
  const uint32_t* src = reinterpret_cast<const uint32_t*>(data);
  uint32_t* dst = reinterpret_cast<uint32_t*>(addr);
  const uint32_t nWords = (sizeof(PersistedGps) + 3U) / 4U;

  noInterrupts();
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  NVMCTRL->ADDR.reg = addr / 2;
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_ER;
  while (!NVMCTRL->INTFLAG.bit.READY) {}

  for (uint32_t i = 0; i < nWords; i++) {
    while (!NVMCTRL->INTFLAG.bit.READY) {}
    dst[i] = src[i];
    while (!NVMCTRL->INTFLAG.bit.READY) {}
  }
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

// Ancrage d'horloge pour calculer l'age du fix a partir de l'epoch GPS.
// clockKnown reste false apres un reset (millis remis a zero) tant qu'aucune
// nouvelle trame I2C n'a re-ancre l'horloge -> age "inconnu" (A-).
uint32_t clockEpochAnchor = 0;
uint32_t millisAnchorForClock = 0;
bool     clockKnown = false;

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
  // Apres un reset, on ne connait pas l'heure courante (millis remis a zero) :
  // clockKnown reste false -> l'age sera "A-" jusqu'a la prochaine trame I2C.
  lastFixMillis = effectiveMillis();
  clockKnown = false;
  // Eviter un ping immediat au boot avec une position flash deja vieillie.
  lastLoRaPingMs = effectiveMillis();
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
  // ACK immediat si un fix est en cache : le Linkit lit l'ACK ~100 ms apres
  // l'ecriture, souvent avant que loop() ait traite la trame.
  if (haveFix) {
    i2cAckByte = I2C_ACK_FIX_CACHED;
  }
}

void requestEvent() {
  Wire.write(i2cAckByte);
}

// Etat I2C : 0x02 si un fix est en cache, 0x01 sinon (critere de succes Linkit).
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

  if (n != sizeof(LoRaGPSData) || frame.header != 0xAA || !verifyChecksum(&frame)) {
    updateI2cAck();
    return;
  }

  if (frame.valid == 1) {
    noInterrupts();
    memcpy((void*)&lastFix, &frame, sizeof(LoRaGPSData));
    lastFixMillis = effectiveMillis();
    haveFix = true;
    interrupts();
    saveFixToFlash();
    if (bootWaitingFix) {
      bootWaitingFix = false;
    }
    // Re-ancrage de l'horloge sur l'epoch du fix (si le Linkit connait l'heure).
    if (frame.gpsEpoch != 0) {
      clockEpochAnchor = frame.gpsEpoch;
      millisAnchorForClock = effectiveMillis();
      clockKnown = true;
    }
    // Resync du timer ping LoRa sur chaque fix I2C.
    lastLoRaPingMs = effectiveMillis();
    updateI2cAck();
    // TX LoRa [NEW] immédiate (Linkit valide sur ACK 0x02, TX LoRa indépendante).
    transmitPosition(true);
    return;
  }

  // valid==0 : pas de fix GPS cote Linkit. La trame porte alors l'heure
  // courante du RTC Linkit dans gpsEpoch -> re-ancrer l'horloge dessus pour
  // calculer un age de fix fiable (independant du compteur de veille du Feather).
  // On ne touche PAS au fix en cache (lastFix), seulement a l'horloge.
  if (frame.gpsEpoch != 0) {
    clockEpochAnchor = frame.gpsEpoch;
    millisAnchorForClock = effectiveMillis();
    clockKnown = true;
  }

  // Emettre quand meme en LoRa :
  // - fix en cache -> ping [PING] avec derniere position connue
  // - pas de cache  -> NOFIX explicite
  updateI2cAck();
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
    // Age calcule a partir de l'epoch GPS (robuste a un reset Feather). Si
    // l'horloge n'est pas ancree (post-reset, en attente d'une trame) -> "A-".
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
    // Autoriser un deep sleep immediat si le Linkit a deja relache le wake.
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
  // effectiveMillis() = millis() + temps de veille credite. millis() seul est
  // gele en standby : sans ca le ping ne devient jamais "du" apres un sleep
  // (donc aucun ping R quand le Linkit n'a pas de fix a transmettre).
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
  LowPower.sleep(thisSleep);
  inDeepSleep = false;

  // millis() fige en standby : crediter la tranche complete sur timeout RTC.
  // Sur reveil GPIO (Linkit), ne pas crediter une tranche entiere (evite les
  // pings en rafale) ; millis() peut avoir avance si la plateforme l'ajuste.
  const uint32_t msDelta = millis() - msBeforeSleep;
  if (deepSleepEndedByGpio) {
    deepSleepEndedByGpio = false;
    if (msDelta > 0) {
      elapsedSleepMs += msDelta;
    }
  } else {
    elapsedSleepMs += thisSleep;
  }

  restoreAfterDeepSleep();
  awakeUntilMs = millis() + 5000UL;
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

  if (bootWaitingFix && !haveFix) {
    idleWithI2c();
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
