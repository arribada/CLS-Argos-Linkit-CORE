// GPS LoRa Transmitter - Esclave I2C pour Adafruit Feather M0 RFM96 LoRa 433 MHz
//
// Connexions :
//   I2C (Linkit TWIM0 = bus externe, connecteur J5) :
//     SDA Feather pin 20 -> Linkit J5 EXT1_GPIO1 (nRF P1.14)
//     SCL Feather pin 21 -> Linkit J5 EXT1_GPIO2 (nRF P1.13)
//     GND commun
//     Pull-ups : internes nRF (~13 kOhm) activees par le driver TWIM ; si les
//     fronts sont trop mous a 400 kHz (fils longs), ajouter 4,7 kOhm vers 3V3.
//     (Anciennement TWIM1 P0.27/P0.15 via l'empreinte MS5803 : bus partage avec
//      le DAC Argos MCP4716 -> deplace sur TWIM0 pour isoler le PA Argos.)
//   Réveil GPIO (Linkit J5 EXT1_GPIO3 = nRF P1.01) :
//     J5 EXT1_GPIO3 -> Feather pin 5 (WAKE_PIN)
//     Linkit au repos : LOW, pendant acquisition GPS : HIGH
//
// Protocole :
//   - Ping LoRa toutes les LORA_PING_MS avec dernière position (token R)
//   - Token N émis immédiatement à chaque fix I2C valide. Le Linkit présente
//     deux fois la même trame, après deux bursts Argos consécutifs : deux TX
//     LoRa partent donc dans deux fenêtres calmes distinctes afin d'augmenter
//     la probabilité de réception (voir LoraBridgeService).
//   - ACK I2C read : 0x00 trame rejetée (taille/en-tête/checksum), 0x01 prêt
//     sans fix en cache, 0x02 trame validée / fix en cache (succès Linkit).
//     L'ACK est calculé dans l'ISR de réception sur la trame qui vient d'être
//     reçue : 0x02 garantit que CETTE trame a été acceptée.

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

#define I2C_ACK_BAD_FRAME  0x00
#define I2C_ACK_READY      0x01
#define I2C_ACK_FIX_CACHED 0x02

// Limiter l'usure du NVM (endurance garantie 25k cycles par rangee sur SAMD21) :
// au plus une sauvegarde flash par heure (le premier fix apres boot est toujours
// sauvegarde). Une position de secours vieille d'une heure suffit au recovery.
#define FLASH_SAVE_MIN_INTERVAL_MS (60UL * 60UL * 1000UL)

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
// La structure doit tenir dans une seule page NVM (64 o) pour un unique WP.
static_assert(sizeof(PersistedGps) <= 64, "PersistedGps must fit in one NVM page");

static void flashPersistWrite(const PersistedGps* data) {
  const uint32_t addr = FLASH_PERSIST_ADDR;
  const uint32_t* src = reinterpret_cast<const uint32_t*>(data);
  volatile uint32_t* dst = reinterpret_cast<volatile uint32_t*>(addr);
  const uint32_t nWords = (sizeof(PersistedGps) + 3U) / 4U;

  noInterrupts();
  // Ecriture manuelle obligatoire : avec MANW=0 (defaut), le page buffer n'est
  // committe que si l'on ecrit le DERNIER mot d'une page (16 mots), ce qui
  // n'arrive jamais ici (7 mots) -> sans PBC/WP explicites, rien n'est persiste.
  NVMCTRL->CTRLB.bit.MANW = 1;

  // Effacer la rangee (256 o), ADDR en unites de 16 bits
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  NVMCTRL->ADDR.reg = addr / 2;
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_ER;
  while (!NVMCTRL->INTFLAG.bit.READY) {}

  // Vider le page buffer puis le remplir (ecritures 32 bits)
  NVMCTRL->CTRLA.reg = NVMCTRL_CTRLA_CMDEX_KEY | NVMCTRL_CTRLA_CMD_PBC;
  while (!NVMCTRL->INTFLAG.bit.READY) {}
  for (uint32_t i = 0; i < nWords; i++) {
    dst[i] = src[i];
  }

  // Committer la page en flash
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

// Ancrage d'horloge pour calculer l'age du fix a partir de l'epoch GPS.
// clockKnown reste false apres un reset (millis remis a zero) tant qu'aucune
// nouvelle trame I2C n'a re-ancre l'horloge -> age "inconnu" (A-).
uint32_t clockEpochAnchor = 0;
uint32_t millisAnchorForClock = 0;
bool     clockKnown = false;

// Sauvegarde flash differee (voir serviceDeferredFlashSave) : jamais pendant
// que le Linkit dialogue sur l'I2C, et pas plus d'une fois par heure.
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
    // Préchauffe réelle : l'oscillateur du SX127x ne démarre qu'à la SORTIE du
    // mode sleep, et la FIFO n'y est pas accessible. Un simple delay() radio
    // encore en sleep ne stabilise rien ; RadioHead (send()) passe en standby
    // puis écrit la FIFO sans attendre. On force donc le standby ici, puis on
    // laisse l'oscillateur/PLL se stabiliser avant le remplissage FIFO.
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
  // Apres un reset, on ne connait pas l'heure courante (millis remis a zero) :
  // clockKnown reste false -> l'age sera "A-" jusqu'a la prochaine trame I2C.
  lastFixMillis = effectiveMillis();
  clockKnown = false;
  // Eviter un ping immediat au boot avec une position flash deja vieillie.
  lastLoRaPingMs = effectiveMillis();
}

// Ecrit le fix en flash seulement quand le Linkit a relache la ligne de reveil :
// l'ecriture NVM (erase + write) coupe les interruptions plusieurs ms, pendant
// lesquelles l'esclave I2C etirerait SCL -- or le bus est partage cote Linkit
// avec le DAC Argos MCP4716. Garde-fou : forcer apres 30 s si le wake reste haut.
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

  // ACK immediat (le Linkit le lit ~100 ms apres l'ecriture, souvent avant que
  // loop() ait traite la trame) mais base sur la validite de la trame RECUE :
  // le checksum XOR de 20 octets se calcule en quelques us, meme en ISR.
  // Ainsi 0x02 ne peut plus signifier "un vieux fix existe en cache" alors que
  // la trame fraiche vient d'etre corrompue sur le bus.
  bool frameOk = false;
  if (n == sizeof(LoRaGPSData) && i2cRxBuf[0] == 0xAA) {
    uint8_t cs = 0;
    for (uint8_t i = 0; i < sizeof(LoRaGPSData) - 1; i++) {
      cs ^= i2cRxBuf[i];
    }
    frameOk = (cs == i2cRxBuf[sizeof(LoRaGPSData) - 1]);
  }
  if (!frameOk) {
    i2cAckByte = I2C_ACK_BAD_FRAME;             // -> le Linkit reessaie
  } else if (i2cRxBuf[1] == 1) {
    i2cAckByte = I2C_ACK_FIX_CACHED;            // fix valide, mis en cache par loop()
  } else {
    i2cAckByte = haveFix ? I2C_ACK_FIX_CACHED : I2C_ACK_READY;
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

  // L'ACK a deja ete fixe dans receiveEvent (0x00 si trame rejetee) : ne pas
  // le reecrire ici, le Linkit peut le lire avant que loop() ne tourne.
  if (n != sizeof(LoRaGPSData) || frame.header != 0xAA || !verifyChecksum(&frame)) {
    return;
  }

  if (frame.valid == 1) {
    noInterrupts();
    memcpy((void*)&lastFix, &frame, sizeof(LoRaGPSData));
    lastFixMillis = effectiveMillis();
    haveFix = true;
    interrupts();
    // Sauvegarde flash differee : l'ecriture NVM coupe les interruptions
    // plusieurs ms (l'esclave I2C etirerait SCL en plein dialogue Linkit).
    // Elle sera faite par serviceDeferredFlashSave() une fois le wake relache.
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
    // Re-ancrage de l'horloge sur l'epoch du fix (si le Linkit connait l'heure).
    if (frame.gpsEpoch != 0) {
      clockEpochAnchor = frame.gpsEpoch;
      millisAnchorForClock = effectiveMillis();
      clockKnown = true;
    }
    // Resync du timer ping LoRa sur chaque fix I2C.
    lastLoRaPingMs = effectiveMillis();
    // TX LoRa [NEW] immédiate (Linkit valide sur ACK 0x02, TX LoRa indépendante).
    // Le Linkit a déjà synchronisé cet instant juste après un burst Argos.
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
  // Fermer la fenetre de course : si le Linkit a leve le wake entre le test de
  // loop() et maintenant, ne pas partir dormir avec l'I2C coupe (Wire.end()),
  // sinon il epuiserait ses 15 s de retries pendant notre tranche de 60 s.
  bool slept = false;
  if (!deepSleepEndedByGpio && digitalRead(WAKE_PIN) == LOW) {
    LowPower.sleep(thisSleep);
    slept = true;
  }
  inDeepSleep = false;

  const bool wokenByGpio = deepSleepEndedByGpio;
  deepSleepEndedByGpio = false;

  // millis() fige en standby : crediter la tranche complete sur timeout RTC.
  // Sur reveil GPIO (Linkit) ou sommeil annule, ne pas crediter une tranche
  // entiere (evite les pings en rafale).
  const uint32_t msDelta = millis() - msBeforeSleep;
  if (wokenByGpio || !slept) {
    if (msDelta > 0) {
      elapsedSleepMs += msDelta;
    }
  } else {
    elapsedSleepMs += thisSleep;
  }

  restoreAfterDeepSleep();
  // Maintien d'eveil seulement si le Linkit nous a reveilles (dialogue I2C
  // imminent). Sur simple timeout RTC, se rendormir des le prochain tour de
  // loop() : l'ancien maintien systematique de 5 s coutait ~8 % du temps
  // eveille pour rien (5 s par tranche de 60 s).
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
    // Dormir aussi en attendant le premier fix : le Linkit leve la ligne de
    // reveil avant chaque envoi I2C, rien ne peut donc etre rate en standby.
    // (Avant : LowPower.idle(100) en boucle indefiniment -> surconsommation.)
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
