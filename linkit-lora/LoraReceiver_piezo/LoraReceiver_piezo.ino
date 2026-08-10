// Feather9x_RX Optimized for Maximum Range and Reliability
// -*- mode: C++ -*-
// Optimized version for receiver with TFT display and buzzer
// Corrections et optimisations pour la portée maximale et la fiabilité

#include <SPI.h>
#include <RH_RF95.h>
#include <PeakDetection.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <Servo.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>

#define TFT_CS   9
#define TFT_DC   10
#define BUZZERPIN 11

Servo buzzerServo;

PeakDetection peakDetection;

int lastValue = -999;
int lastLiveRssi = -999;
uint32_t noSignalTimer = 0;
uint32_t lastPacketTime = 0;
uint32_t lastRssiCheck = 0;
int bestValue = -999;    // Meilleur RSSI (moins négatif)
int worstValue = -999;   // Pire RSSI (plus négatif)
uint16_t packetCount = 0;
uint16_t signalDetections = 0; // Nouveau: compteur de détections de signal
bool firstPacket = true;
bool signalDetected = false;   // Nouveau: flag pour signal détecté

// --- Dernière position GPS reçue et âge du fix ---
// Formats émetteur :
//   #<count> N|R <lat>,<lon> SV<n> F<fix> A<age_s> <volt>   (N=nouveau fix, R=ping cache)
//   #<count> N|R NOFIX A- <volt>
char     lastLat[16]   = "---";
char     lastLon[16]   = "---";
int      lastNumSV     = -1;
int      lastFixType   = -1;
long     fixAgeAtRx    = -1;
float    lastVoltage   = -1.0f;
char     lastMsgKind    = '?';     // 'N' = nouveau fix, 'R' = ping répété
uint32_t fixRxMillis   = 0;
bool     haveGpsData   = false;
uint32_t lastAgeRefresh = 0;

// Variables pour le graphique RSSI en temps réel
const int RSSI_HISTORY_SIZE = 50;  // Nombre de valeurs RSSI à garder en mémoire
int rssiHistory[RSSI_HISTORY_SIZE]; // Historique des valeurs RSSI
int rssiHistoryIndex = 0;          // Index actuel dans l'historique
bool rssiHistoryInitialized = false; // Flag pour savoir si l'historique est initialisé
uint32_t lastGraphUpdate = 0;
uint32_t lastLiveRssiDraw = 0;

bool tftRefreshEnabled = true;  // false pendant un bip (SPI TFT libéré)

const uint32_t RSSI_CHECK_MS   = 250;  // lecture RSSI LoRa
const uint32_t LIVE_RSSI_MS    = 250;  // texte "RSSI Live"
const uint32_t GRAPH_UPDATE_MS = 400;  // graphe barres

// --- Diagnostic réception (à retirer une fois la cause confirmée) ---
// rxGood = paquets reçus avec CRC valide (livrés par rf95.available()).
// rxBad  = paquets reçus mais REJETÉS (CRC invalide / FIFO corrompu).
// Si rxBad grimpe à chaque "passage" visible sur le graphe alors que rxGood
// reste à 0, c'est bien une corruption de la lecture FIFO (contention SPI TFT)
// ou un désaccord de config modem, et non un problème de portée.
uint16_t lastRxGood = 0;
uint16_t lastRxBad  = 0;
uint32_t lastRxStatsPrint = 0;

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC);

// Feather M0 w/Radio
#define RFM95_CS 8
#define RFM95_INT 3
#define RFM95_RST 4

// Même fréquence que l'émetteur
#define RF95_FREQ 434.0

// Singleton instance of the radio driver
RH_RF95 rf95(RFM95_CS, RFM95_INT);

// Configuration identique à l'émetteur pour portée maximale
void setupLoRaForMaxRange() {
  // D'abord définir la fréquence
  rf95.setFrequency(RF95_FREQ);
  
  // Configuration individuelle des paramètres pour portée maximale
  rf95.setSignalBandwidth(62500);    // 62.5 kHz
  rf95.setCodingRate4(8);            // 4/8 pour robustesse max
  rf95.setSpreadingFactor(12);       // SF12 pour portée max
  rf95.setTxPower(20, false);        // Au cas où on a besoin d'émettre
  
  // Alternative: utiliser configuration prédéfinie proche
  // rf95.setModemConfig(RH_RF95::Bw125Cr48Sf4096); // Configuration longue portée disponible
  
  Serial.println("LoRa RX configuré pour portée maximale (même config que TX)");
  Serial.println("- SF12 (4096 chips/symbol)");
  Serial.println("- BW 62.5 kHz");
  Serial.println("- CR 4/8");
}

// Piezo piloté en PWM type Servo — SPI TFT coupé le temps du bip.
void buzzerPrepare() {
  digitalWrite(RFM95_CS, HIGH);
  digitalWrite(TFT_CS, HIGH);
  if (!buzzerServo.attached()) {
    buzzerServo.attach(BUZZERPIN);
  }
}

void buzzerPing() {
  tftRefreshEnabled = false;
  buzzerPrepare();
  buzzerServo.writeMicroseconds(1500);
  delay(250);
  buzzerServo.writeMicroseconds(1000);
  tftRefreshEnabled = true;
}

void buzzerPeak() {
  tftRefreshEnabled = false;
  buzzerPrepare();
  buzzerServo.writeMicroseconds(2000);
  delay(250);
  buzzerServo.writeMicroseconds(1000);
  tftRefreshEnabled = true;
}

void playPacketBeep(int peak) {
  if (peak == 1) {
    buzzerPeak();
  } else {
    buzzerPing();
  }
}

void setup() {
  Serial.begin(9600);
  delay(1000);
  Serial.println("=== LoRa Receiver Optimized v2.0 ===");

  buzzerServo.attach(BUZZERPIN);
  buzzerServo.writeMicroseconds(1000);

  // Initialise l'écran TFT
  tft.begin();
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(0, 0);
  tft.println("LoRa Receiver v2.0");
  tft.println("Long Range Mode");
  tft.println("Searching...");

  // Initialise le détecteur de piques
  peakDetection.begin(48, 1, 0.6);
  
  // Initialise l'historique RSSI pour le graphique
  for (int i = 0; i < RSSI_HISTORY_SIZE; i++) {
    rssiHistory[i] = 0; // Valeur neutre pour indiquer "pas de données"
  }

  // Initialise le module LoRa - UNE SEULE FOIS
  pinMode(RFM95_RST, OUTPUT);
  digitalWrite(RFM95_RST, HIGH);
  digitalWrite(RFM95_CS, HIGH);

  // Reset LoRa module
  digitalWrite(RFM95_RST, LOW);
  delay(10);
  digitalWrite(RFM95_RST, HIGH);
  delay(10);
  
  if (!rf95.init()) {
    Serial.println("Erreur: Échec initialisation LoRa");
    tft.fillScreen(ILI9341_RED);
    tft.setCursor(0, 100);
    tft.setTextColor(ILI9341_WHITE);
    tft.println("ERREUR LoRa INIT");
    while (1);
  }

  // Configuration optimisée UNIQUE
  setupLoRaForMaxRange();
  
  Serial.println("Récepteur prêt - En attente de signaux...");
  
  // Écran d'accueil
  tft.fillScreen(ILI9341_BLACK);
  displayHeader();
  displayStatus("RECHERCHE...", ILI9341_YELLOW);

  // Bips de démarrage après init TFT + LoRa (même contexte que en réception)
  for (int i = 0; i < 3; i++) {
    buzzerPing();
    delay(200);
  }
  
  noSignalTimer = millis();
}

void updateLiveRssiDisplay(int rssi) {
  if (!tftRefreshEnabled) return;
  lastLiveRssi = rssi;
  int y = tft.height() - 70;
  tft.fillRect(0, y, tft.width(), 10, ILI9341_BLACK);
  tft.setTextSize(1);
  tft.setCursor(0, y);
  tft.setTextColor(ILI9341_ORANGE, ILI9341_BLACK);
  tft.print("RSSI Live: ");
  tft.print(rssi);
  tft.print(" dBm");
}

// Nouvelle fonction: surveille le RSSI en continu pour détecter même les signaux partiels
void checkRSSIContinuous() {
  uint32_t currentTime = millis();
  
  if (currentTime - lastRssiCheck < RSSI_CHECK_MS) return;
  lastRssiCheck = currentTime;
  
  int currentRSSI;
  if (rf95.available()) {
    currentRSSI = (lastLiveRssi > -999) ? lastLiveRssi : rf95.lastRssi();
  } else {
    uint8_t rssiReg = rf95.spiRead(0x1B);
    currentRSSI = -164 + rssiReg;
  }

  updateRSSIStats(currentRSSI);
  addRSSIToHistory(currentRSSI);

  const int SIGNAL_THRESHOLD = -135;

  if (currentRSSI > SIGNAL_THRESHOLD) {
    if (!signalDetected) {
      signalDetected = true;
      signalDetections++;
      Serial.print("Signal détecté! RSSI: ");
      Serial.print(currentRSSI);
      Serial.println(" dBm (message peut-être incomplet)");
      buzzerPing(); // avant tout SPI TFT
    }
  } else if (signalDetected) {
    signalDetected = false;
    Serial.println("Signal perdu");
  }

  if (currentTime - lastLiveRssiDraw >= LIVE_RSSI_MS) {
    lastLiveRssiDraw = currentTime;
    updateLiveRssiDisplay(currentRSSI);
  }

  if (currentTime - lastGraphUpdate >= GRAPH_UPDATE_MS) {
    drawRSSIGraph();
  }
}

// Diagnostic : surveille les compteurs CRC de RadioHead (Serial seulement).
// Affiche dès qu'une erreur CRC survient (paquet vu mais rejeté), et un état
// périodique toutes les 5 s.
void checkRxStats() {
  uint16_t good = rf95.rxGood();
  uint16_t bad  = rf95.rxBad();

  if (bad != lastRxBad) {
    Serial.print(">>> CRC ERROR (paquet recu mais rejete). rxBad=");
    Serial.print(bad);
    Serial.print(" rxGood=");
    Serial.print(good);
    Serial.print(" RSSI(pkt)=");
    Serial.println(rf95.lastRssi());
    lastRxBad = bad;
  }
  if (good != lastRxGood) {
    Serial.print(">>> CRC OK (paquet livre). rxGood=");
    Serial.print(good);
    Serial.print(" rxBad=");
    Serial.println(bad);
    lastRxGood = good;
  }

  uint32_t now = millis();
  if (now - lastRxStatsPrint > 5000) {
    lastRxStatsPrint = now;
    Serial.print("[STATS] rxGood=");
    Serial.print(good);
    Serial.print(" rxBad=");
    Serial.print(bad);
    Serial.print(" signalDetections=");
    Serial.println(signalDetections);
  }
}

void loop() {

  // Priorité absolue : réception LoRa avant tout SPI (TFT ou stats)
  if (rf95.available()) { 
    uint8_t buf[RH_RF95_MAX_MESSAGE_LEN];
    uint8_t len = sizeof(buf);
    
    if (rf95.recv(buf, &len)) {
      lastPacketTime = millis();
      noSignalTimer = millis();
      packetCount++;
      buf[len < sizeof(buf) ? len : sizeof(buf) - 1] = 0;
      
      int rssiValue = rf95.lastRssi();
      int snrValue = rf95.lastSNR();

      // Bip en premier (bloque le TFT le temps du Servo PWM)
      {
        double data = (double)rssiValue / 100.0 + 1.5;
        peakDetection.add(data);
        playPacketBeep(peakDetection.getPeak());
      }

      updateRSSIStats(rssiValue);
      addRSSIToHistory(rssiValue);
      
      Serial.print("RX COMPLET #"); Serial.print(packetCount);
      Serial.print(": "); Serial.print((char*)buf);
      Serial.print(" RSSI: "); Serial.print(rssiValue);
      Serial.print("dBm, SNR: "); Serial.print(snrValue); Serial.println("dB");
      
      parseGpsMessage((char*)buf);

      displayHeader();
      displayRSSI(rssiValue, snrValue);
      displayGpsInfo();

      if (firstPacket) {
        circle();
        firstPacket = false;
        displayStatus("MESSAGE COMPLET", ILI9341_GREEN);
      } else if (rssiValue > lastValue) {
        up();
      } else if (rssiValue < lastValue) {
        down();
      } else {
        circle();
      }

      lastLiveRssi = rssiValue;
      lastValue = rssiValue;
    } else {
      Serial.println("WARN: recv() echoue alors que available()==true");
    }
  } else {
    // Pas de message complet - mais on continue la surveillance RSSI
    uint32_t currentTime = millis();
    
    // Timeout plus raisonnable : 30 secondes au lieu de compter jusqu'à 1M
    if (currentTime - noSignalTimer > 30000) {
      if (!signalDetected) { // Seulement si aucun signal détecté
        displayStatus("AUCUN SIGNAL", ILI9341_RED);
        Serial.println("Timeout: Aucun signal depuis 30 secondes");
      }
      noSignalTimer = currentTime; // Reset pour éviter spam
    }
  }

  checkRxStats();

  // Surveillance RSSI / graphe (SPI réduit)
  checkRSSIContinuous();

  // Rafraîchir l'âge du dernier fix une fois par seconde
  if (haveGpsData && (millis() - lastAgeRefresh >= 1000)) {
    lastAgeRefresh = millis();
    displayGpsInfo();
  }

  delay(10); // Petite pause pour éviter saturation CPU
}

void updateRSSIStats(int rssi) {
  if (firstPacket || rssi > bestValue) {
    bestValue = rssi;
  }
  if (firstPacket || rssi < worstValue) {
    worstValue = rssi;
  }
}

void displayHeader() {
  if (!tftRefreshEnabled) return;
  tft.fillRect(0, 0, tft.width(), 72, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, 0);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.println("LoRa Remora RX v2.1");
  
  tft.setTextSize(1);
  tft.print("Paquets: "); tft.println(packetCount);
  tft.print("Freq: "); tft.print(RF95_FREQ); tft.println(" MHz");
  tft.print("SF12/BW62.5/CR4:8");
}

void displayRSSI(int rssi, int snr) {
  if (!tftRefreshEnabled) return;
  tft.fillRect(0, 80, tft.width(), 48, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, 80);
  tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
  tft.print("RSSI:");
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.print(rssi); tft.println("dBm");
  
  tft.setTextSize(2);
  tft.print("SNR: "); tft.print(snr); tft.println("dB");
  
  // Statistiques
  tft.setTextSize(1);
  tft.print("Best: "); tft.print(bestValue); tft.print("dBm  ");
  tft.print("Worst: "); tft.print(worstValue); tft.println("dBm");
}

// Analyse un message reçu et met à jour la dernière position / l'âge du fix.
// Tolérant à l'ordre des champs : on identifie chaque token par sa forme.
//   - token contenant ',' -> "lat,lon"
//   - token "SV<n>"        -> nombre de satellites
//   - token "A<n>" / "A-"  -> âge du fix en secondes (ou inconnu)
void parseGpsMessage(const char* msg) {
  char tmp[RH_RF95_MAX_MESSAGE_LEN];
  strncpy(tmp, msg, sizeof(tmp) - 1);
  tmp[sizeof(tmp) - 1] = '\0';

  bool foundCoord = false;
  bool foundNofix = false;
  long age = -1;
  int  numSV = -1;
  int  fixType = -1;
  char kind = '?';
  float voltage = -1.0f;

  char* tok = strtok(tmp, " \r\n");
  while (tok != NULL) {
    if (tok[0] == '#') {
      // numéro de paquet : ignoré ici
    } else if (tok[0] == 'N' && tok[1] == '\0') {
      kind = 'N';
    } else if (tok[0] == 'R' && tok[1] == '\0') {
      kind = 'R';
    } else if (strcmp(tok, "NOFIX") == 0) {
      foundNofix = true;
    } else {
      char* comma = strchr(tok, ',');
      if (comma != NULL) {
        *comma = '\0';
        strncpy(lastLat, tok, sizeof(lastLat) - 1);
        lastLat[sizeof(lastLat) - 1] = '\0';
        strncpy(lastLon, comma + 1, sizeof(lastLon) - 1);
        lastLon[sizeof(lastLon) - 1] = '\0';
        foundCoord = true;
      } else if (tok[0] == 'S' && tok[1] == 'V') {
        numSV = atoi(tok + 2);
      } else if (tok[0] == 'F' && isdigit((unsigned char)tok[1])) {
        fixType = atoi(tok + 1);
      } else if (tok[0] == 'A' && (tok[1] == '-' || isdigit((unsigned char)tok[1]))) {
        age = (tok[1] == '-') ? -1 : atol(tok + 1);
      } else {
        // Dernier token numérique décimal = tension batterie émetteur
        char* endp = NULL;
        float v = strtof(tok, &endp);
        if (endp != tok && (*endp == '\0' || *endp == 'f')) {
          voltage = v;
        }
      }
    }
    tok = strtok(NULL, " \r\n");
  }

  fixRxMillis = millis();
  fixAgeAtRx  = age;
  lastMsgKind = kind;
  if (voltage >= 0.0f) {
    lastVoltage = voltage;
  }
  if (foundCoord) {
    haveGpsData = true;
    if (numSV >= 0) lastNumSV = numSV;
    if (fixType >= 0) lastFixType = fixType;
  } else if (foundNofix) {
    haveGpsData = false;
  }
}

// Affiche un nombre de secondes sous forme lisible : "12s", "3m05s", "1h02m".
void printDuration(long totalSec) {
  if (totalSec < 0) {
    tft.print("inconnu");
    return;
  }
  long h = totalSec / 3600;
  long m = (totalSec % 3600) / 60;
  long s = totalSec % 60;
  char buf[16];
  if (h > 0) {
    snprintf(buf, sizeof(buf), "%ldh%02dm", h, (int)m);
  } else if (m > 0) {
    snprintf(buf, sizeof(buf), "%ldm%02ds", m, (int)s);
  } else {
    snprintf(buf, sizeof(buf), "%lds", s);
  }
  tft.print(buf);
}

// Affiche la dernière position GPS reçue et le temps écoulé depuis le fix.
void displayGpsInfo() {
  if (!tftRefreshEnabled) return;
  tft.fillRect(0, 130, tft.width(), 58, ILI9341_BLACK);
  tft.setCursor(0, 130);

  if (!haveGpsData) {
    tft.setTextColor(ILI9341_DARKGREY, ILI9341_BLACK);
    tft.setTextSize(1);
    tft.println("GPS: en attente de position...");
    if (lastVoltage >= 0.0f) {
      tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
      tft.print("Batt TX: ");
      tft.print(lastVoltage, 1);
      tft.println(" V");
    }
    return;
  }

  tft.setTextColor(ILI9341_GREEN, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.print("Lat: "); tft.println(lastLat);
  tft.print("Lon: "); tft.println(lastLon);
  tft.setTextSize(1);
  long elapsed = (fixAgeAtRx >= 0)
                 ? (fixAgeAtRx + (long)((millis() - fixRxMillis) / 1000UL))
                 : -1;

  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print("Fix il y a ");
  if (elapsed >= 0 && elapsed > 600) {
    tft.setTextColor(ILI9341_ORANGE, ILI9341_BLACK);
  } else {
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  }
  printDuration(elapsed);

  if (lastMsgKind == 'N') {
    tft.setTextColor(ILI9341_GREEN, ILI9341_BLACK);
    tft.print("  [NEW]");
  } else if (lastMsgKind == 'R') {
    tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
    tft.print("  [PING]");
  }

  if (lastVoltage >= 0.0f) {
    tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
    tft.print("  Batt: ");
    tft.print(lastVoltage, 1);
    tft.println(" V");
  }
}

void displayStatus(const char* status, uint16_t color) {
  if (!tftRefreshEnabled) return;
  tft.setTextSize(2);
  tft.setCursor(0, 200); // Déplacé plus haut pour laisser place au graphique
  tft.setTextColor(color, ILI9341_BLACK);
  tft.print(status);
  tft.print("          "); // Effacer ancien texte
}

void clearSymbol() {
  if (!tftRefreshEnabled) return;
  tft.fillRect(180, 78, 40, 40, ILI9341_BLACK);
}

void circle() {
  // Indicateur signal stable - signe égal
  clearSymbol();
  tft.fillRect(184, 86, 32, 8, ILI9341_WHITE);
  tft.fillRect(184, 102, 32, 8, ILI9341_WHITE);
}

void up() {
  // Plus - signal s'améliore
  clearSymbol();
  tft.fillRect(196, 82, 8, 32, ILI9341_GREEN);
  tft.fillRect(184, 94, 32, 8, ILI9341_GREEN);
}

void down() {
  // Moins - signal se dégrade  
  clearSymbol();
  tft.fillRect(184, 94, 32, 8, ILI9341_RED);
}

// Fonction pour ajouter une nouvelle valeur RSSI à l'historique
void addRSSIToHistory(int rssi) {
  rssiHistory[rssiHistoryIndex] = rssi;
  rssiHistoryIndex = (rssiHistoryIndex + 1) % RSSI_HISTORY_SIZE;
  
  if (!rssiHistoryInitialized) {
    rssiHistoryInitialized = true;
  }
}

// Fonction pour dessiner le graphique RSSI en barres avec défilement fluide
void drawRSSIGraph() {
  if (!tftRefreshEnabled) return;

  uint32_t currentTime = millis();
  if (currentTime - lastGraphUpdate < GRAPH_UPDATE_MS) return;
  lastGraphUpdate = currentTime;

  const int GRAPH_WIDTH = tft.width();
  const int GRAPH_HEIGHT = 60;
  const int GRAPH_Y_START = tft.height() - GRAPH_HEIGHT;

  tft.fillRect(0, GRAPH_Y_START, GRAPH_WIDTH, GRAPH_HEIGHT, ILI9341_BLACK);

  if (!rssiHistoryInitialized) {
    tft.setTextSize(1);
    tft.setCursor(10, GRAPH_Y_START + 15);
    tft.setTextColor(ILI9341_DARKGREY);
    tft.print("En attente de signaux RSSI...");
    return;
  }

  tft.fillRect(1, GRAPH_Y_START + 1, GRAPH_WIDTH - 2, GRAPH_HEIGHT - 2, ILI9341_BLACK);
  
  // Calculer les limites RSSI pour l'échelle
  int minRSSI = -120;
  int maxRSSI = -20;
  int validDataCount = 0;
  
  // Trouver les valeurs min/max dans l'historique
  for (int i = 0; i < RSSI_HISTORY_SIZE; i++) {
    if (rssiHistory[i] != 0) { // Ignorer les valeurs non initialisées
      validDataCount++;
      if (rssiHistory[i] < minRSSI) minRSSI = rssiHistory[i];
      if (rssiHistory[i] > maxRSSI) maxRSSI = rssiHistory[i];
    }
  }
  
  // Dessiner les barres dans l'ordre chronologique (plus ancienne à gauche)
  for (int i = 0; i < RSSI_HISTORY_SIZE; i++) {
    int realIndex = (rssiHistoryIndex - RSSI_HISTORY_SIZE + i + RSSI_HISTORY_SIZE) % RSSI_HISTORY_SIZE;

    if (rssiHistory[realIndex] != 0) {
      int barX = (GRAPH_WIDTH * i) / RSSI_HISTORY_SIZE;
      int barEnd = (GRAPH_WIDTH * (i + 1)) / RSSI_HISTORY_SIZE;
      int barW = barEnd - barX;
      if (barW < 1) barW = 1;

      int barHeight = map(rssiHistory[realIndex], minRSSI, maxRSSI, 2, GRAPH_HEIGHT - 2);
      barHeight = constrain(barHeight, 2, GRAPH_HEIGHT - 2);
      int barY = GRAPH_Y_START + GRAPH_HEIGHT - barHeight;
      
      // Couleur basée sur la valeur RSSI (vert = bon, rouge = mauvais)
      uint16_t barColor;
      if (rssiHistory[realIndex] > -80) {
        barColor = ILI9341_GREEN;
      } else if (rssiHistory[realIndex] > -90) {
        barColor = ILI9341_YELLOW;
      } else if (rssiHistory[realIndex] > -110) {
        barColor = ILI9341_ORANGE;
      } else {
        barColor = ILI9341_RED;
      }
      
      // Dessiner la barre (répartie sur toute la largeur écran)
      tft.fillRect(barX, barY, barW - 1, barHeight, barColor);
    }
  }
}
