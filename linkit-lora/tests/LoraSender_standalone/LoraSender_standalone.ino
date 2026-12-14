// Emetteur LoRa autonome pour Adafruit Feather M0 RFM96 433 MHz.
//
// Cette variante ne necessite aucune connexion a la carte Linkit. Elle reprend
// les parametres radio et le format de message de LoraSender, puis emet une
// trame toutes les 10 secondes (mesurees entre les debuts d'emission).

#include <SPI.h>
#include <RH_RF95.h>
#include <Adafruit_SleepyDog.h>

#define RFM95_CS   8
#define RFM95_INT  3
#define RFM95_RST  4
#define RF95_FREQ  434.0

#define SEND_INTERVAL_MS  (10UL * 1000UL)
#define LED_MINIMAL_USAGE true
#define SEND_FULL_TEST_FRAME true

#define TEST_LATITUDE  "43.6045000"
#define TEST_LONGITUDE "1.4440000"
#define TEST_NUM_SV    8
#define TEST_FIX_TYPE  3

RH_RF95 rf95(RFM95_CS, RFM95_INT);

uint16_t packetCount = 0;
uint32_t lastTransmitStartMs = 0;
bool hasTransmitted = false;

void setupLoRaForMaxRange() {
  rf95.setFrequency(RF95_FREQ);
  rf95.setSignalBandwidth(62500);
  rf95.setCodingRate4(8);
  rf95.setSpreadingFactor(12);
  rf95.setTxPower(20, false);
}

float readBatteryVoltage() {
  return analogRead(A7) * 3.3f / 1024.0f * 2.0f;
}

void transmitTestMessage() {
  lastTransmitStartMs = millis();

  const float voltage = readBatteryVoltage();
  char message[96];

  if (SEND_FULL_TEST_FRAME) {
    snprintf(message, sizeof(message),
             "#%u R %s,%s SV%u F%u A%lu %.1f\n",
             packetCount,
             TEST_LATITUDE,
             TEST_LONGITUDE,
             TEST_NUM_SV,
             TEST_FIX_TYPE,
             (unsigned long)(millis() / 1000UL),
             voltage);
  } else {
    snprintf(message, sizeof(message),
             "#%u R NOFIX A- %.1f\n",
             packetCount,
             voltage);
  }

  Watchdog.disable();
  if (!LED_MINIMAL_USAGE) {
    digitalWrite(LED_BUILTIN, HIGH);
  }

  const bool queued = rf95.send((uint8_t*)message, strlen(message));
  const bool sent = queued && rf95.waitPacketSent(10000);

  if (!LED_MINIMAL_USAGE) {
    digitalWrite(LED_BUILTIN, LOW);
  }
  Watchdog.enable(16000);

  Serial.print(sent ? "TX OK: " : "TX ECHEC: ");
  Serial.print(message);

  packetCount++;
  hasTransmitted = true;
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  Serial.begin(115200);
  delay(100);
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
      digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
      delay(200);
    }
  }

  setupLoRaForMaxRange();

  Serial.println("Emetteur LoRa autonome pret (periode: 10 s)");
  for (uint8_t i = 0; i < 3; i++) {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(100);
    digitalWrite(LED_BUILTIN, LOW);
    delay(100);
  }
}

void loop() {
  Watchdog.reset();

  const uint32_t now = millis();
  if (!hasTransmitted ||
      (uint32_t)(now - lastTransmitStartMs) >= SEND_INTERVAL_MS) {
    transmitTestMessage();
  }

  delay(10);
}
