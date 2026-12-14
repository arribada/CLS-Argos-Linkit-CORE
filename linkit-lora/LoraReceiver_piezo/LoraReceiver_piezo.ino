// Feather9x_RX Optimized for Maximum Range and Reliability
// -*- mode: C++ -*-
// Optimized version for receiver with TFT display and buzzer
// Fixes and optimisations for maximum range and reliability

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

// Passive piezo: ~50 % square wave via tone(). Most piezo discs are
// loudest around 3–4 kHz; adjust BUZZER_FREQ_HZ if needed.
#define BUZZER_FREQ_HZ   4000
#define BUZZER_BEEP_MS   250

// Maintenance option: set to false to debug the SPI bus without
// initialising or refreshing the display.
#define TFT_ENABLED true

// --- Screen layout (ILI9341 240x320 portrait) ---
// Three labelled areas: SIGNAL (RSSI/SNR), LAST GPS FIX (position + fix age),
// LAST MESSAGE (radio link freshness + TX battery). Readability first: GPS
// coordinates in size 3, black on a white band; everything else in size 2;
// no grey on black (white everywhere).
#define Y_TITLE      0     // title (size 2)
#define Y_COUNTERS   18    // "Pkt / Rej" (size 2)
#define Y_FREQ       36    // frequency + modem config (size 1)
#define Y_RSSI       48    // RSSI (size 2)
#define Y_SNR        66    // SNR (size 2)
#define Y_BESTWORST  84    // best/worst (size 1)
#define Y_FIX_LABEL  96    // "LAST GPS FIX" (size 2)
#define Y_BAND       114   // white band behind the coordinates
#define BAND_H       56    // band height (2 lines of size 3 + margins)
#define Y_LAT        117   // latitude (size 3, black on white)
#define Y_LON        143   // longitude (size 3, black on white)
#define Y_FIX_AGE    172   // fix age + SV + type (size 2)
#define Y_MSG_LABEL  192   // "LAST MESSAGE" + [NEW]/[PING] (size 2)
#define Y_MSG_AGE    210   // time since last packet + TX battery (size 2)
#define Y_STATUS     230   // status (size 2)
// Trend symbol area (right of the RSSI/SNR block)
#define SYM_X        196
#define SYM_Y        48

PeakDetection peakDetection;

int lastValue = -999;
int lastLiveRssi = -999;
uint32_t noSignalTimer = 0;
uint32_t lastPacketTime = 0;
uint32_t lastRssiCheck = 0;
int bestValue = -999;    // Best RSSI (least negative)
int worstValue = -999;   // Worst RSSI (most negative)
uint16_t packetCount = 0;
uint16_t signalDetections = 0; // New: signal detection counter
bool firstPacket = true;
bool signalDetected = false;   // New: signal detected flag

// --- Last received GPS position and fix age ---
// Transmitter formats:
//   #<count> N|R <lat>,<lon> SV<n> F<fix> A<age_s> <volt>   (N=new fix, R=cached ping)
//   #<count> N|R NOFIX A- <volt>
char     lastLat[16]   = "---";
char     lastLon[16]   = "---";
int      lastNumSV     = -1;
int      lastFixType   = -1;
long     fixAgeAtRx    = -1;
float    lastVoltage   = -1.0f;
char     lastMsgKind    = '?';     // 'N' = new fix, 'R' = repeated ping
uint32_t fixRxMillis   = 0;
bool     haveGpsData   = false;
uint32_t lastAgeRefresh = 0;

// Variables for the real-time RSSI graph
const int RSSI_HISTORY_SIZE = 50;  // Number of RSSI values kept in memory
int rssiHistory[RSSI_HISTORY_SIZE]; // RSSI value history
int rssiHistoryIndex = 0;          // Current index in the history
bool rssiHistoryInitialized = false; // Whether the history has been initialised
uint32_t lastGraphUpdate = 0;
uint32_t lastLiveRssiDraw = 0;

bool tftRefreshEnabled = TFT_ENABLED;  // false during a beep or if the TFT is disabled

const uint32_t RSSI_CHECK_MS   = 250;  // LoRa RSSI read
const uint32_t LIVE_RSSI_MS    = 250;  // "RSSI Live" text
const uint32_t GRAPH_UPDATE_MS = 400;  // bar graph

// TFT updates are queued and processed one at a time. This prevents a full
// refresh from hogging the SPI bus during RX.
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
int pendingSymbol = 0; // -1: falling, 0: stable, 1: rising
uint8_t rssiDrawPhase = 0;
char pendingStatus[24] = "";
uint16_t pendingStatusColor = ILI9341_WHITE;

// The graph is drawn column by column, from a consistent snapshot.
bool graphRequested = false;
bool graphDrawing = false;
int graphDrawIndex = 0;
int graphSnapshot[RSSI_HISTORY_SIZE];
int graphMinRssi = -120;
int graphMaxRssi = -20;

// The beep is non-blocking too: the radio keeps being polled.
bool buzzerActive = false;
uint32_t buzzerStopAt = 0;

// --- Reception diagnostics (to be removed once the cause is confirmed) ---
// rxGood = packets received with a valid CRC (delivered by rf95.available()).
// rxBad  = packets received but REJECTED (invalid CRC / corrupted FIFO).
// If rxBad rises on each "pass" visible on the graph while rxGood stays at 0,
// it is a FIFO read corruption (TFT SPI contention) or a modem config
// mismatch, not a range problem.
uint16_t lastRxGood = 0;
uint16_t lastRxBad  = 0;
uint32_t lastRxStatsPrint = 0;

Adafruit_ILI9341 tft = Adafruit_ILI9341(TFT_CS, TFT_DC);

// Feather M0 w/Radio
#define RFM95_CS 8
#define RFM95_INT 3
#define RFM95_RST 4

// Same frequency as the transmitter
#define RF95_FREQ 434.0

// Singleton instance of the radio driver
RH_RF95 rf95(RFM95_CS, RFM95_INT);

// Same configuration as the transmitter, for maximum range
void setupLoRaForMaxRange() {
  // Set the frequency first
  rf95.setFrequency(RF95_FREQ);
  
  // Set each parameter individually for maximum range
  rf95.setSignalBandwidth(62500);    // 62.5 kHz
  rf95.setCodingRate4(8);            // 4/8 for maximum robustness
  rf95.setSpreadingFactor(12);       // SF12 for maximum range
  rf95.setTxPower(20, false);        // In case we need to transmit
  
  // Alternative: use a close predefined configuration
  // rf95.setModemConfig(RH_RF95::Bw125Cr48Sf4096); // Available long-range configuration
  
  Serial.println("LoRa RX configured for maximum range (same config as TX)");
  Serial.println("- SF12 (4096 chips/symbol)");
  Serial.println("- BW 62.5 kHz");
  Serial.println("- CR 4/8");
}

// Passive piezo: tone() on BUZZERPIN. The TFT is frozen during the beep so
// as not to load the SPI bus while the radio keeps priority.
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

  // Firmly deselect both peripherals before any SPI activity.
  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  pinMode(RFM95_CS, OUTPUT);
  digitalWrite(RFM95_CS, HIGH);

  // Passive piezo silent (no square wave).
  buzzerPrepare();
  digitalWrite(BUZZERPIN, LOW);

  if (TFT_ENABLED) {
    // Initialise the TFT display
    tft.begin();
    tft.fillScreen(ILI9341_BLACK);
    tft.setTextColor(ILI9341_WHITE);
    tft.setTextSize(2);
    tft.setCursor(0, 0);
    tft.println("LoRa Receiver v2.2");
    tft.println("Long Range Mode");
    tft.println("Searching...");
  }

  // Initialise the peak detector
  peakDetection.begin(48, 1, 0.6);
  
  // Initialise the RSSI history for the graph
  for (int i = 0; i < RSSI_HISTORY_SIZE; i++) {
    rssiHistory[i] = 0; // Neutral value meaning "no data"
  }

  // Initialise the LoRa module - ONCE ONLY
  pinMode(RFM95_RST, OUTPUT);
  digitalWrite(RFM95_RST, HIGH);
  digitalWrite(RFM95_CS, HIGH);

  // Reset LoRa module
  digitalWrite(RFM95_RST, LOW);
  delay(10);
  digitalWrite(RFM95_RST, HIGH);
  delay(10);
  
  if (!rf95.init()) {
    Serial.println("Error: LoRa initialisation failed");
    if (TFT_ENABLED) {
      tft.fillScreen(ILI9341_RED);
      tft.setCursor(0, 100);
      tft.setTextColor(ILI9341_WHITE);
      tft.println("LoRa INIT ERROR");
    }
    while (1);
  }

  // SINGLE optimised configuration
  setupLoRaForMaxRange();

  // NOTE: do NOT use SPI.usingInterrupt(pin) here. Depending on the SAMD core
  // version, it masks (1 << pin) instead of (1 << EIC_line): pin 3 =
  // PA09 = EXTINT[9], so the call masked line 3 -> no protection at all.
  // TFT/radio SPI contention protection is done at NVIC level in
  // serviceDisplay() and checkRSSIContinuous() (see those functions).
  
  Serial.println("Receiver ready - waiting for signals...");
  
  if (TFT_ENABLED) {
    // Home screen: all labelled areas are drawn up front
    // (position and message show "---" until something is received).
    tft.fillScreen(ILI9341_BLACK);
    displayHeader();
    displayGpsInfo();
    displayMsgAge();
    displayStatus("SEARCHING...", ILI9341_YELLOW);
  }

  // Start-up beeps after TFT + LoRa init (same context as during reception)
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

// New function: monitors RSSI continuously to detect even partial signals
void checkRSSIContinuous() {
  uint32_t currentTime = millis();
  
  if (currentTime - lastRssiCheck < RSSI_CHECK_MS) return;
  lastRssiCheck = currentTime;
  
  int currentRSSI;
  if (rf95.available()) {
    currentRSSI = (lastLiveRssi > -999) ? lastLiveRssi : rf95.lastRssi();
  } else {
    // Protected register read: if the RxDone ISR (which also uses SPI) fired
    // in the middle of this read, both transfers would be corrupted.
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
      Serial.print("Signal detected! RSSI: ");
      Serial.print(currentRSSI);
      Serial.println(" dBm (message may be incomplete)");
      startBuzzer(BUZZER_BEEP_MS);
    }
  } else if (signalDetected) {
    signalDetected = false;
    Serial.println("Signal lost");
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

// Diagnostics: monitors RadioHead CRC counters (Serial + "Rej" counter on
// the TFT via headerDirty). Prints as soon as a CRC error occurs (packet seen
// but rejected), plus a periodic status every 5 s.
void checkRxStats() {
  uint16_t good = rf95.rxGood();
  uint16_t bad  = rf95.rxBad();

  if (bad != lastRxBad) {
    Serial.print(">>> CRC ERROR (packet received but rejected). rxBad=");
    Serial.print(bad);
    Serial.print(" rxGood=");
    Serial.print(good);
    Serial.print(" RSSI(pkt)=");
    Serial.println(rf95.lastRssi());
    lastRxBad = bad;
    headerDirty = true;  // refresh the "Rej" counter on the TFT
  }
  if (good != lastRxGood) {
    Serial.print(">>> CRC OK (packet delivered). rxGood=");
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

  // Top priority: LoRa reception before any SPI (TFT or stats)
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

      // The beep starts here, but its end is handled without delay().
      {
        double data = (double)rssiValue / 100.0 + 1.5;
        peakDetection.add(data);
        playPacketBeep(peakDetection.getPeak());
      }

      updateRSSIStats(rssiValue);
      addRSSIToHistory(rssiValue);
      
      Serial.print("RX COMPLETE #"); Serial.print(packetCount);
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
      Serial.println("WARN: recv() failed while available()==true");
    }
  } else {
    // No complete message - but keep monitoring RSSI
    uint32_t currentTime = millis();
    
    // More sensible timeout: 30 seconds instead of counting to 1M
    if (currentTime - noSignalTimer > 30000) {
      if (!signalDetected) { // Only if no signal detected
        queueStatus("NO SIGNAL", ILI9341_RED);
        Serial.println("Timeout: no signal for 30 seconds");
      }
      noSignalTimer = currentTime; // Reset to avoid spamming
    }
  }

  checkRxStats();

  // RSSI / graph monitoring (reduced SPI)
  checkRSSIContinuous();

  // Refresh the fix age and last message age once per second
  if (millis() - lastAgeRefresh >= 1000) {
    lastAgeRefresh = millis();
    if (haveGpsData) gpsAgeDirty = true;
    msgAgeDirty = true;
  }

  // A single small TFT slice per pass, only if no packet is waiting.
  serviceDisplay();
}

void displayPacketCount() {
  tft.fillRect(0, Y_COUNTERS, tft.width(), 16, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setCursor(0, Y_COUNTERS);
  tft.setTextColor(ILI9341_WHITE, ILI9341_BLACK);
  tft.print("Pkt:");
  tft.print(packetCount);
  // rxBad() reads a plain RadioHead RAM counter (no SPI access):
  // packets seen by the radio but rejected (invalid CRC / corrupted FIFO).
  uint16_t bad = rf95.rxBad();
  tft.setTextColor((bad > 0) ? ILI9341_RED : ILI9341_WHITE, ILI9341_BLACK);
  tft.print(" Rej:");
  tft.print(bad);
}

// Splits the RSSI area into three slices so control is yielded between them.
// Fills stop at SYM_X so the trend symbol is not erased.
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

// Cooperative TFT scheduler: at most one area (or column) per pass.
//
// SPI anti-contention: RadioHead reads the radio FIFO INSIDE the DIO0
// interrupt (RxDone), on the same SPI bus as the TFT. If that ISR fires in the
// middle of a TFT draw, both transfers get corrupted (packet rejected, rxBad++).
// So the EIC is masked (NVIC) during each drawing slice: the DIO0 edge stays
// latched (INTFLAG + NVIC pending) and the ISR runs as soon as it is unmasked,
// at worst ~25 ms late (the radio FIFO keeps the packet). No frame is lost.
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

// Parses a received message and updates the last position / fix age.
// Tolerant to field order: each token is identified by its shape.
//   - token containing ',' -> "lat,lon"
//   - token "SV<n>"         -> number of satellites
//   - token "A<n>" / "A-"   -> fix age in seconds (or unknown)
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
      // packet number: ignored here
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
        // Last decimal numeric token = transmitter battery voltage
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

// Prints a number of seconds in readable form: "12s", "3m05s", "1h02m".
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

// "Fix age" line (LAST GPS FIX area), refreshed once per second.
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

// LAST GPS FIX area: label + coordinates (key information: size 3,
// black on a white band) + fix age.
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

// LAST LORA MESSAGE area: label + type ([NEW]/[PING]) + time elapsed since
// the last packet + transmitter battery voltage. Refreshed every second:
// beyond 11 min without a packet (ping expected every 10 min), the time
// turns red = radio link lost.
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
  // Stable signal indicator - equals sign
  clearSymbol();
  tft.fillRect(SYM_X + 4, SYM_Y + 8, 32, 8, ILI9341_WHITE);
  tft.fillRect(SYM_X + 4, SYM_Y + 24, 32, 8, ILI9341_WHITE);
}

void up() {
  // Plus - signal improving
  clearSymbol();
  tft.fillRect(SYM_X + 16, SYM_Y + 4, 8, 32, ILI9341_GREEN);
  tft.fillRect(SYM_X + 4, SYM_Y + 16, 32, 8, ILI9341_GREEN);
}

void down() {
  // Minus - signal degrading
  clearSymbol();
  tft.fillRect(SYM_X + 4, SYM_Y + 16, 32, 8, ILI9341_RED);
}

// Adds a new RSSI value to the history
void addRSSIToHistory(int rssi) {
  rssiHistory[rssiHistoryIndex] = rssi;
  rssiHistoryIndex = (rssiHistoryIndex + 1) % RSSI_HISTORY_SIZE;
  
  if (!rssiHistoryInitialized) {
    rssiHistoryInitialized = true;
  }
}

// Draws a single graph column per call.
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
