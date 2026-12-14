// Variante de diagnostic issue de LoraSender.ino :
// configuration et trames de production, sans I2C ni veille.

#include <SPI.h>
#include <RH_RF95.h>
#include <Adafruit_SleepyDog.h>

#if defined(__SAMD21G18A__)
#define FLASH_PERSIST_ADDR 0x0003DF00UL
#endif

#define RFM95_CS   8
#define RFM95_INT  3
#define RFM95_RST  4
#define RF95_FREQ  434.0
#define LORA_PING_MS (10UL * 1000UL)

struct __attribute__((packed)) LoRaGPSData {
  uint8_t header;
  uint8_t valid;
  int32_t lat;
  int32_t lon;
  uint32_t gpsEpoch;
  uint32_t hAcc;
  uint8_t numSV;
  uint8_t fixType;
  uint8_t checksum;
};
static_assert(sizeof(LoRaGPSData) == 21, "LoRaGPSData size mismatch!");

struct PersistedGps {
  uint32_t magic;
  LoRaGPSData fix;
};

const uint32_t PERSIST_MAGIC = 0x47505331UL;
RH_RF95 rf95(RFM95_CS, RFM95_INT);

LoRaGPSData lastFix;
bool haveFix = false;
uint16_t packetCount = 0;
uint32_t lastLoRaPingMs = 0;

uint8_t calculateChecksum(const uint8_t* data, size_t len) {
  uint8_t checksum = 0;
  for (size_t i = 0; i < len; i++) {
    checksum ^= data[i];
  }
  return checksum;
}

bool verifyChecksum(const LoRaGPSData* data) {
  return calculateChecksum(reinterpret_cast<const uint8_t*>(data),
                           sizeof(LoRaGPSData) - 1) == data->checksum;
}

void loadFixFromFlash() {
#if defined(__SAMD21G18A__)
  PersistedGps persisted;
  memcpy(&persisted,
         reinterpret_cast<const void*>(FLASH_PERSIST_ADDR),
         sizeof(PersistedGps));

  if (persisted.magic == PERSIST_MAGIC &&
      persisted.fix.valid == 1 &&
      verifyChecksum(&persisted.fix)) {
    lastFix = persisted.fix;
    haveFix = true;
    Serial.println("Fix valide charge depuis la flash");
  } else {
    Serial.println("Aucun fix valide en flash : envoi de NOFIX");
  }
#else
  Serial.println("Lecture flash indisponible sur cette cible");
#endif
}

void setupLoRaForMaxRange() {
  rf95.setFrequency(RF95_FREQ);
  rf95.setSignalBandwidth(62500);
  rf95.setCodingRate4(8);
  rf95.setSpreadingFactor(12);
  rf95.setTxPower(20, false);
}

void formatCoord(int32_t value, char* out, size_t size) {
  long integerPart = (long)(value / 10000000L);
  long fractionalPart = (long)(value % 10000000L);
  if (fractionalPart < 0) {
    fractionalPart = -fractionalPart;
  }
  const char* sign = (value < 0 && integerPart == 0) ? "-" : "";
  snprintf(out, size, "%s%ld.%07ld", sign, integerPart, fractionalPart);
}

void transmitPosition() {
  const uint32_t txStartMs = millis();
  const float voltage = analogRead(A7) * 3.3f / 1024.0f * 2.0f;
  char message[96];

  if (haveFix) {
    char latStr[16];
    char lonStr[16];
    formatCoord(lastFix.lat, latStr, sizeof(latStr));
    formatCoord(lastFix.lon, lonStr, sizeof(lonStr));
    snprintf(message, sizeof(message),
             "#%u R %s,%s SV%u F%u A- %.1f\n",
             packetCount,
             latStr,
             lonStr,
             lastFix.numSV,
             lastFix.fixType,
             voltage);
  } else {
    snprintf(message, sizeof(message),
             "#%u R NOFIX A- %.1f\n",
             packetCount,
             voltage);
  }

  Serial.print("[TX start=");
  Serial.print(txStartMs);
  Serial.print(" ms] ");
  Serial.print(message);

  Watchdog.disable();
  const bool queued =
    rf95.send(reinterpret_cast<uint8_t*>(message), strlen(message));
  const bool sent = queued && rf95.waitPacketSent(10000);
  Watchdog.enable(16000);

  Serial.print("[TX result] queued=");
  Serial.print(queued ? "oui" : "non");
  Serial.print(" sent=");
  Serial.print(sent ? "oui" : "non");
  Serial.print(" duree=");
  Serial.print(millis() - txStartMs);
  Serial.println(" ms");

  packetCount++;
  lastLoRaPingMs = millis();
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  Serial.begin(115200);
  delay(100);
  Serial.println("=== Test LoraSender sans I2C ni veille ===");

  loadFixFromFlash();
  Watchdog.enable(16000);

  pinMode(RFM95_RST, OUTPUT);
  digitalWrite(RFM95_RST, HIGH);
  delay(100);
  digitalWrite(RFM95_RST, LOW);
  delay(10);
  digitalWrite(RFM95_RST, HIGH);
  delay(10);

  if (!rf95.init()) {
    Serial.println("ERREUR: initialisation RFM95 impossible");
    while (1) {
      Watchdog.reset();
      digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
      delay(200);
    }
  }

  setupLoRaForMaxRange();
  lastLoRaPingMs = millis();
  Serial.println("Radio prête, premier envoi dans 10 secondes");
}

void loop() {
  Watchdog.reset();

  if ((uint32_t)(millis() - lastLoRaPingMs) >= LORA_PING_MS) {
    transmitPosition();
  }

  delay(10);
}
