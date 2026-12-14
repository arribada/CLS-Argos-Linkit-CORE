// Récepteur LoRa minimal pour isoler les erreurs CRC.
//
// Le TFT peut rester physiquement connecté, mais il n'est jamais initialisé ni
// utilisé. Sa ligne CS est maintenue activement à HIGH pour libérer le bus SPI.
// Aucun buzzer, Servo, lecture RSSI continue ou accès SPI TFT.

#include <SPI.h>
#include <RH_RF95.h>

#define RFM95_CS   8
#define RFM95_INT  3
#define RFM95_RST  4
#define TFT_CS     9
#define RF95_FREQ  434.0

RH_RF95 rf95(RFM95_CS, RFM95_INT);

uint16_t lastRxGood = 0;
uint16_t lastRxBad = 0;
uint32_t lastStatsMs = 0;

void setupLoRaForMaxRange() {
  rf95.setFrequency(RF95_FREQ);
  rf95.setSignalBandwidth(62500);
  rf95.setCodingRate4(8);
  rf95.setSpreadingFactor(12);
  rf95.setTxPower(20, false);
}

void printTimestamp() {
  Serial.print("[t=");
  Serial.print(millis());
  Serial.print(" ms] ");
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("=== Récepteur LoRa minimal ===");
  Serial.println("TFT non initialise, TFT_CS force HIGH");
  Serial.println("buzzer=OFF RSSI polling=OFF");

  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(RFM95_CS, OUTPUT);
  digitalWrite(RFM95_CS, HIGH);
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
      delay(1000);
    }
  }

  setupLoRaForMaxRange();
  lastRxGood = rf95.rxGood();
  lastRxBad = rf95.rxBad();
  Serial.println("Radio prête: 434 MHz, SF12, BW62.5, CR4/8");
}

void loop() {
  if (rf95.available()) {
    uint8_t buffer[RH_RF95_MAX_MESSAGE_LEN];
    uint8_t length = sizeof(buffer);

    if (rf95.recv(buffer, &length)) {
      buffer[length < sizeof(buffer) ? length : sizeof(buffer) - 1] = '\0';
      printTimestamp();
      Serial.print("CRC OK good=");
      Serial.print(rf95.rxGood());
      Serial.print(" bad=");
      Serial.print(rf95.rxBad());
      Serial.print(" RSSI=");
      Serial.print(rf95.lastRssi());
      Serial.print(" SNR=");
      Serial.print(rf95.lastSNR());
      Serial.print(" message=");
      Serial.print(reinterpret_cast<char*>(buffer));
      lastRxGood = rf95.rxGood();
    }
  }

  const uint16_t good = rf95.rxGood();
  const uint16_t bad = rf95.rxBad();

  if (bad != lastRxBad) {
    printTimestamp();
    Serial.print("CRC ERROR good=");
    Serial.print(good);
    Serial.print(" bad=");
    Serial.print(bad);
    Serial.print(" lastRSSI=");
    Serial.println(rf95.lastRssi());
    lastRxBad = bad;
  }

  if (good != lastRxGood) {
    lastRxGood = good;
  }

  const uint32_t now = millis();
  if ((uint32_t)(now - lastStatsMs) >= 5000UL) {
    lastStatsMs = now;
    printTimestamp();
    Serial.print("STATS good=");
    Serial.print(good);
    Serial.print(" bad=");
    Serial.println(bad);
  }
}
