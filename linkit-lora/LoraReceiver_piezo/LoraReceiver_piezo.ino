// Feather9x_RX Optimized for Maximum Range and Reliability
// -*- mode: C++ -*-
// Optimized version for receiver with TFT display and buzzer
// Corrections et optimisations pour la portée maximale et la fiabilité

#include <SPI.h>
#include <RH_RF95.h>
#include <PeakDetection.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>

#define TFT_CS   9
#define TFT_DC   10
#define BUZZERPIN 11

// Piezo passif : square wave ~50 % via tone(). La plupart des pastilles
// sont les plus fortes vers 3–4 kHz ; ajuster BUZZER_FREQ_HZ si besoin.
#define BUZZER_FREQ_HZ   4000
#define BUZZER_BEEP_MS   250

// Option de maintenance : passer à false pour diagnostiquer le bus SPI sans
// initialiser ni rafraîchir l'écran.
#define TFT_ENABLED true

// --- Disposition écran (ILI9341 240x320 portrait) ---
// Trois zones étiquetées : SIGNAL (RSSI/SNR), LAST GPS FIX (position + âge du
// fix), LAST MESSAGE (fraîcheur du lien radio + batterie TX). Priorité de
// lisibilité : coordonnées GPS en taille 3, noir sur bandeau blanc ; le reste
// en taille 2 ; pas de gris sur fond noir (blanc partout).
#define Y_TITLE      0     // titre (taille 2)
#define Y_COUNTERS   18    // "Pkt / Rej" (taille 2)
#define Y_FREQ       36    // fréquence + config modem (taille 1)
#define Y_RSSI       48    // RSSI (taille 2)
#define Y_SNR        66    // SNR (taille 2)
#define Y_BESTWORST  84    // best/worst (taille 1)
#define Y_FIX_LABEL  96    // "LAST GPS FIX" (taille 2)
#define Y_BAND       114   // bandeau blanc des coordonnées
#define BAND_H       56    // hauteur du bandeau (2 lignes taille 3 + marges)
#define Y_LAT        117   // latitude (taille 3, noir sur blanc)
#define Y_LON        143   // longitude (taille 3, noir sur blanc)
#define Y_FIX_AGE    172   // âge du fix + SV + type (taille 2)
#define Y_MSG_LABEL  192   // "LAST MESSAGE" + [NEW]/[PING] (taille 2)
#define Y_MSG_AGE    210   // temps depuis le dernier paquet + batt TX (taille 2)
#define Y_STATUS     230   // statut (taille 2)
// Zone symbole de tendance (à droite du bloc RSSI/SNR)
#define SYM_X        196
#define SYM_Y        48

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

bool tftRefreshEnabled = TFT_ENABLED;  // false pendant un bip ou si TFT désactivé

const uint32_t RSSI_CHECK_MS   = 250;  // lecture RSSI LoRa
const uint32_t LIVE_RSSI_MS    = 250;  // texte "RSSI Live"
const uint32_t GRAPH_UPDATE_MS = 400;  // graphe barres

// Les mises à jour TFT sont mises en file puis traitées une par une. Cela
// évite qu'un rafraîchissement complet monopolise le bus SPI pendant la RX.
bool headerDirty = false;
bool rssiDirty = false;
bool gpsDirty = false;
bool gpsAgeDirty = false;
bool msgAgeDirty = false;
bool statusDirty = false;
bool symbolDirty = false;
bool liveRssiDirty = false;
int pendingRssi = -999;
int pendingSnr = 0;
int pendingSymbol = 0; // -1: baisse, 0: stable, 1: hausse
uint8_t rssiDrawPhase = 0;
char pendingStatus[24] = "";
uint16_t pendingStatusColor = ILI9341_WHITE;

// Le graphe est dessiné colonne par colonne, avec un instantané cohérent.
bool graphRequested = false;
bool graphDrawing = false;
int graphDrawIndex = 0;
int graphSnapshot[RSSI_HISTORY_SIZE];
int graphMinRssi = -120;
int graphMaxRssi = -20;

// Le bip est également non bloquant : la radio continue d'être interrogée.
bool buzzerActive = false;
uint32_t buzzerStopAt = 0;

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

// Piezo passif : tone() sur BUZZERPIN. TFT figé le temps du bip pour ne pas
// charger le bus SPI pendant que la radio reste prioritaire.
void buzzerPrepare() {
  digitalWrite(RFM95_CS, HIGH);
  digitalWrite(TFT_CS, HIGH);
  pinMode(BUZZERPIN, OUTPUT);
}

void stopBuzzer() {
  noTone(BUZZERPIN);
  digitalWrite(BUZZERPIN, LOW);
  buzzerActive = false;
  tftRefreshEnabled = TFT_ENABLED;
}

void startBuzzer(uint16_t durationMs) {
  tftRefreshEnabled = false;
  buzzerPrepare();
  tone(BUZZERPIN, BUZZER_FREQ_HZ);
  buzzerStopAt = millis() + durationMs;
  buzzerActive = true;
}

void serviceBuzzer() {
  if (!buzzerActive || (int32_t)(millis() - buzzerStopAt) < 0) return;
  stopBuzzer();
}

void playPacketBeep(int peak) {
  (void)peak;
  startBuzzer(BUZZER_BEEP_MS);
}

void queueStatus(const char* status, uint16_t color) {
  strncpy(pendingStatus, status, sizeof(pendingStatus) - 1);
  pendingStatus[sizeof(pendingStatus) - 1] = '\0';
  pendingStatusColor = color;
  statusDirty = true;
}

void setup() {
  Serial.begin(9600);
  delay(1000);
  Serial.println("=== LoRa Receiver Optimized v2.0 ===");

  // Désélectionner fermement les deux périphériques avant toute activité SPI.
  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(RFM95_CS, OUTPUT);
  digitalWrite(RFM95_CS, HIGH);

  // Piezo passif au silence (pas de square wave).
  buzzerPrepare();
  digitalWrite(BUZZERPIN, LOW);

  if (TFT_ENABLED) {
    // Initialise l'écran TFT
    tft.begin();
    tft.fillScreen(ILI9341_BLACK);
    tft.setTextColor(ILI9341_WHITE);
    tft.setTextSize(2);
    tft.setCursor(0, 0);
    tft.println("LoRa Receiver v2.2");
    tft.println("Long Range Mode");
    tft.println("Searching...");
  }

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
    if (TFT_ENABLED) {
      tft.fillScreen(ILI9341_RED);
      tft.setCursor(0, 100);
      tft.setTextColor(ILI9341_WHITE);
      tft.println("LoRa INIT ERROR");
    }
    while (1);
  }

  // Configuration optimisée UNIQUE
  setupLoRaForMaxRange();

  // NOTE : ne PAS utiliser SPI.usingInterrupt(pin) ici. Selon la version du
  // core SAMD, il masque (1 << pin) au lieu de (1 << ligne_EIC) : pin 3 =
  // PA09 = EXTINT[9], l'appel masquait la ligne 3 -> aucune protection.
  // La protection anti-contention SPI TFT/radio est faite au niveau NVIC
  // dans serviceDisplay() et checkRSSIContinuous() (voir ces fonctions).
  
  Serial.println("Récepteur prêt - En attente de signaux...");
  
  if (TFT_ENABLED) {
    // Écran d'accueil : toutes les zones étiquetées sont dessinées d'emblée
    // (position et message affichent "---" tant que rien n'est reçu).
    tft.fillScreen(ILI9341_BLACK);
    displayHeader();
    displayGpsInfo();
    displayMsgAge();
    displayStatus("SEARCHING...", ILI9341_YELLOW);
  }

  // Bips de démarrage après init TFT + LoRa (même contexte que en réception)
  for (int i = 0; i < 3; i++) {
    startBuzzer(BUZZER_BEEP_MS);
    delay(BUZZER_BEEP_MS);
    stopBuzzer();
    delay(200);
  }
  tftRefreshEnabled = TFT_ENABLED;
  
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
  tft.print("Live RSSI: ");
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
    // Lecture registre protégée : si l'ISR RxDone (qui utilise aussi le SPI)
    // tombait au milieu de cette lecture, les deux transferts se corrompraient.
    NVIC_DisableIRQ(EIC_IRQn);
    uint8_t rssiReg = rf95.spiRead(0x1B);
    NVIC_EnableIRQ(EIC_IRQn);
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
      startBuzzer(BUZZER_BEEP_MS);
    }
  } else if (signalDetected) {
    signalDetected = false;
    Serial.println("Signal perdu");
  }

  if (currentTime - lastLiveRssiDraw >= LIVE_RSSI_MS) {
    lastLiveRssiDraw = currentTime;
    lastLiveRssi = currentRSSI;
    liveRssiDirty = true;
  }

  if (currentTime - lastGraphUpdate >= GRAPH_UPDATE_MS) {
    lastGraphUpdate = currentTime;
    graphRequested = true;
  }
}

// Diagnostic : surveille les compteurs CRC de RadioHead (Serial + compteur
// "Rejets" sur le TFT via headerDirty). Affiche dès qu'une erreur CRC survient
// (paquet vu mais rejeté), et un état périodique toutes les 5 s.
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
    headerDirty = true;  // rafraîchir le compteur "Rejets" sur le TFT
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
  serviceBuzzer();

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

      // Le bip démarre ici, mais sa fin est gérée sans delay().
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

      pendingRssi = rssiValue;
      pendingSnr = snrValue;
      headerDirty = true;
      rssiDirty = true;
      rssiDrawPhase = 0;
      gpsDirty = true;
      msgAgeDirty = true;

      if (firstPacket) {
        pendingSymbol = 0;
        firstPacket = false;
        queueStatus("MESSAGE RECEIVED", ILI9341_GREEN);
      } else if (rssiValue > lastValue) {
        pendingSymbol = 1;
      } else if (rssiValue < lastValue) {
        pendingSymbol = -1;
      } else {
        pendingSymbol = 0;
      }
      symbolDirty = true;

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
        queueStatus("NO SIGNAL", ILI9341_RED);
        Serial.println("Timeout: Aucun signal depuis 30 secondes");
      }
      noSignalTimer = currentTime; // Reset pour éviter spam
    }
  }

  checkRxStats();

  // Surveillance RSSI / graphe (SPI réduit)
  checkRSSIContinuous();

  // Rafraîchir une fois par seconde l'âge du fix et celui du dernier message
  if (millis() - lastAgeRefresh >= 1000) {
    lastAgeRefresh = millis();
    if (haveGpsData) gpsAgeDirty = true;
    msgAgeDirty = true;
  }

  // Une seule petite tranche TFT par tour, uniquement si aucun paquet n'attend.
  serviceDisplay();
}

void displayPacketCount() {
  tft.fillRect(0, Y_COUNTERS, tft.width(), 16, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_COUNTERS);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.print("Pkt:");
  tft.print(packetCount);
  // rxBad() lit un simple compteur RAM de RadioHead (pas d'accès SPI) :
  // paquets vus par la radio mais rejetés (CRC invalide / FIFO corrompue).
  uint16_t bad = rf95.rxBad();
  tft.setTextColor((bad > 0) ? ILI9341_RED : ILI9341_WHITE, ILI9341_BLACK);
  tft.print(" Rej:");
  tft.print(bad);
}

// Découpe la zone RSSI en trois tranches afin de rendre la main entre elles.
// Les fills s'arrêtent à SYM_X pour ne pas effacer le symbole de tendance.
bool displayRSSIStep(int rssi, int snr) {
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);

  if (rssiDrawPhase == 0) {
    tft.fillRect(0, Y_RSSI, SYM_X, 16, ILI9341_BLACK);
    tft.setTextSize(2);
    tft.setCursor(0, Y_RSSI);
    tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
    tft.print("RSSI:");
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.print(rssi);
    tft.print("dBm");
  } else if (rssiDrawPhase == 1) {
    tft.fillRect(0, Y_SNR, SYM_X, 16, ILI9341_BLACK);
    tft.setTextSize(2);
    tft.setCursor(0, Y_SNR);
    tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
    tft.print("SNR: ");
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.print(snr);
    tft.print("dB");
  } else {
    tft.fillRect(0, Y_BESTWORST, SYM_X, 8, ILI9341_BLACK);
    tft.setTextSize(1);
    tft.setCursor(0, Y_BESTWORST);
    tft.print("Best: "); tft.print(bestValue); tft.print("dBm  ");
    tft.print("Worst: "); tft.print(worstValue); tft.print("dBm");
  }

  rssiDrawPhase++;
  return rssiDrawPhase >= 3;
}

// Ordonnanceur coopératif TFT : au maximum une zone (ou colonne) par tour.
//
// Anti-contention SPI : RadioHead lit la FIFO radio DANS l'interruption DIO0
// (RxDone), sur le même bus SPI que le TFT. Si cette ISR tombe au milieu d'un
// dessin TFT, les deux transferts se corrompent (paquet rejeté, rxBad++).
// On masque donc l'EIC (NVIC) pendant chaque tranche de dessin : le front
// DIO0 reste latché (INTFLAG + NVIC pending) et l'ISR s'exécute dès le
// démasquage, avec au pire ~25 ms de retard (la FIFO radio conserve le
// paquet). Aucune trame n'est perdue.
void serviceDisplay() {
  if (!TFT_ENABLED || !tftRefreshEnabled || rf95.available()) return;
  digitalWrite(RFM95_CS, HIGH);

  NVIC_DisableIRQ(EIC_IRQn);

  if (headerDirty) {
    displayPacketCount();
    headerDirty = false;
  } else if (rssiDirty) {
    rssiDirty = !displayRSSIStep(pendingRssi, pendingSnr);
  } else if (gpsDirty) {
    displayGpsInfo();
    gpsDirty = false;
    gpsAgeDirty = false;
  } else if (symbolDirty) {
    if (pendingSymbol > 0) up();
    else if (pendingSymbol < 0) down();
    else circle();
    symbolDirty = false;
  } else if (statusDirty) {
    displayStatus(pendingStatus, pendingStatusColor);
    statusDirty = false;
  } else if (liveRssiDirty) {
    updateLiveRssiDisplay(lastLiveRssi);
    liveRssiDirty = false;
  } else if (gpsAgeDirty) {
    displayGpsAge();
    gpsAgeDirty = false;
  } else if (msgAgeDirty) {
    displayMsgAge();
    msgAgeDirty = false;
  } else if (graphRequested || graphDrawing) {
    drawRSSIGraph();
  }

  NVIC_EnableIRQ(EIC_IRQn);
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
  tft.fillRect(0, 0, tft.width(), 44, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_TITLE);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.print("LoRa Remora RX v2.2");

  displayPacketCount();

  tft.setTextSize(1);
  tft.setCursor(0, Y_FREQ);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.print("Freq: "); tft.print(RF95_FREQ);
  tft.print(" MHz  SF12/BW62.5/CR4:8");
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
    tft.print("unknown");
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

// Ligne "âge du fix" (zone LAST GPS FIX), rafraîchie une fois par seconde.
void displayGpsAge() {
  if (!tftRefreshEnabled || !haveGpsData) return;

  tft.fillRect(0, Y_FIX_AGE, tft.width(), 16, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_FIX_AGE);
  long elapsed = (fixAgeAtRx >= 0)
                 ? (fixAgeAtRx + (long)((millis() - fixRxMillis) / 1000UL))
                 : -1;

  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print("GPS ");
  tft.setTextColor((elapsed > 600) ? ILI9341_ORANGE : ILI9341_WHITE,
                   ILI9341_BLACK);
  printDuration(elapsed);

  //tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  //if (lastNumSV >= 0) { tft.print(" SV"); tft.print(lastNumSV); }
  //if (lastFixType >= 0) { tft.print(" "); tft.print(lastFixType); tft.print("D"); }
}

// Zone LAST GPS FIX : étiquette + coordonnées (info prioritaire : taille 3,
// noir sur bandeau blanc) + âge du fix.
void displayGpsInfo() {
  if (!tftRefreshEnabled) return;
  tft.fillRect(0, Y_FIX_LABEL, tft.width(), Y_MSG_LABEL - Y_FIX_LABEL,
               ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_FIX_LABEL);
  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print("LAST GPS FIX");

  if (!haveGpsData) {
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.setCursor(0, Y_LAT);
    tft.print("Waiting for");
    tft.setCursor(0, Y_LON);
    tft.print("position...");
    return;
  }

  tft.fillRect(0, Y_BAND, tft.width(), BAND_H, ILI9341_WHITE);
  tft.setTextSize(3);
  tft.setTextColor(ILI9341_BLACK, ILI9341_WHITE);
  tft.setCursor(4, Y_LAT);
  tft.print(lastLat);
  tft.setCursor(4, Y_LON);
  tft.print(lastLon);

  displayGpsAge();
}

// Zone DERNIER MESSAGE LORA : étiquette + type ([NEW]/[PING]) + temps écoulé
// depuis le dernier paquet + tension batterie émetteur. Rafraîchie chaque
// seconde : au-delà de 11 min sans paquet (ping attendu toutes les 10 min),
// le temps passe en rouge = lien radio perdu.
void displayMsgAge() {
  if (!tftRefreshEnabled) return;

  tft.fillRect(0, Y_MSG_LABEL, tft.width(), 34, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_MSG_LABEL);
  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print("LAST MSG");
  if (lastMsgKind == 'N') {
    tft.setTextColor(ILI9341_GREEN, ILI9341_BLACK);
    tft.print(" [NEW]");
  } else if (lastMsgKind == 'R') {
    tft.setTextColor(ILI9341_YELLOW, ILI9341_BLACK);
    tft.print(" [PING]");
  }

  tft.setCursor(0, Y_MSG_AGE);
  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print("Rx ");
  if (lastPacketTime == 0) {
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.print("---");
    return;
  }
  long elapsed = (long)((millis() - lastPacketTime) / 1000UL);
  tft.setTextColor((elapsed > 660) ? ILI9341_RED : ILI9341_WHITE,
                   ILI9341_BLACK);
  printDuration(elapsed);
  tft.setTextColor(ILI9341_CYAN, ILI9341_BLACK);
  tft.print(" - Bat");

  if (lastVoltage >= 0.0f) {
    tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
    tft.print(" ");
    tft.print(lastVoltage, 1);
    tft.print("V");
  }
}

void displayStatus(const char* status, uint16_t color) {
  if (!tftRefreshEnabled) return;
  tft.fillRect(0, Y_STATUS, tft.width(), 16, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_STATUS);
  tft.setTextColor(color, ILI9341_BLACK);
  tft.print(status);
}

void clearSymbol() {
  if (!tftRefreshEnabled) return;
  tft.fillRect(SYM_X, SYM_Y, 40, 40, ILI9341_BLACK);
}

void circle() {
  // Indicateur signal stable - signe égal
  clearSymbol();
  tft.fillRect(SYM_X + 4, SYM_Y + 8, 32, 8, ILI9341_WHITE);
  tft.fillRect(SYM_X + 4, SYM_Y + 24, 32, 8, ILI9341_WHITE);
}

void up() {
  // Plus - signal s'améliore
  clearSymbol();
  tft.fillRect(SYM_X + 16, SYM_Y + 4, 8, 32, ILI9341_GREEN);
  tft.fillRect(SYM_X + 4, SYM_Y + 16, 32, 8, ILI9341_GREEN);
}

void down() {
  // Moins - signal se dégrade  
  clearSymbol();
  tft.fillRect(SYM_X + 4, SYM_Y + 16, 32, 8, ILI9341_RED);
}

// Fonction pour ajouter une nouvelle valeur RSSI à l'historique
void addRSSIToHistory(int rssi) {
  rssiHistory[rssiHistoryIndex] = rssi;
  rssiHistoryIndex = (rssiHistoryIndex + 1) % RSSI_HISTORY_SIZE;
  
  if (!rssiHistoryInitialized) {
    rssiHistoryInitialized = true;
  }
}

// Dessine une seule colonne du graphe par appel.
void drawRSSIGraph() {
  if (!tftRefreshEnabled) return;

  const int GRAPH_WIDTH = tft.width();
  const int GRAPH_HEIGHT = 60;
  const int GRAPH_Y_START = tft.height() - GRAPH_HEIGHT;

  if (!graphDrawing) {
    if (!graphRequested) return;
    graphRequested = false;
    graphMinRssi = -120;
    graphMaxRssi = -20;

    for (int i = 0; i < RSSI_HISTORY_SIZE; i++) {
      int realIndex = (rssiHistoryIndex + i) % RSSI_HISTORY_SIZE;
      graphSnapshot[i] = rssiHistory[realIndex];
      if (graphSnapshot[i] != 0) {
        if (graphSnapshot[i] < graphMinRssi) graphMinRssi = graphSnapshot[i];
        if (graphSnapshot[i] > graphMaxRssi) graphMaxRssi = graphSnapshot[i];
      }
    }
    graphDrawIndex = 0;
    graphDrawing = true;
  }

  int barX = (GRAPH_WIDTH * graphDrawIndex) / RSSI_HISTORY_SIZE;
  int barEnd = (GRAPH_WIDTH * (graphDrawIndex + 1)) / RSSI_HISTORY_SIZE;
  int barW = barEnd - barX;
  if (barW < 1) barW = 1;
  tft.fillRect(barX, GRAPH_Y_START, barW, GRAPH_HEIGHT, ILI9341_BLACK);

  int value = graphSnapshot[graphDrawIndex];
  if (value != 0) {
    int barHeight = map(value, graphMinRssi, graphMaxRssi, 2, GRAPH_HEIGHT - 2);
    barHeight = constrain(barHeight, 2, GRAPH_HEIGHT - 2);
    int barY = GRAPH_Y_START + GRAPH_HEIGHT - barHeight;
    uint16_t barColor = (value > -80) ? ILI9341_GREEN
                          : (value > -90) ? ILI9341_YELLOW
                          : (value > -110) ? ILI9341_ORANGE
                          : ILI9341_RED;
    tft.fillRect(barX, barY, barW - 1, barHeight, barColor);
  }

  graphDrawIndex++;
  if (graphDrawIndex >= RSSI_HISTORY_SIZE) {
    graphDrawing = false;
  }
}
