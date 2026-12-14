// Standalone PASSIVE piezo buzzer test — Adafruit Feather M0 (same pin as LoraReceiver_piezo).
//
// Wiring:
//   - Piezo signal -> pin 11 (BUZZERPIN)
//   - Other piezo pin -> GND
//   - Passive piezo (no built-in electronics / not a Matek RC buzzer)
//
// Behaviour:
//   1) 3 beeps at 4 kHz at boot
//   2) then loop: 300 ms beep every 1 s, cycling frequency
//   3) LED 13 blinks on each beep (proof that the sketch is running)
//
// Serial 9600: prints the current frequency.
// Send a number (e.g. 2700) + Enter to force a fixed frequency.

#define BUZZERPIN 11
#define LEDPIN    13

static const uint16_t FREQS[] = { 2000, 2700, 3000, 3500, 4000, 4500 };
static const uint8_t  NFREQS  = sizeof(FREQS) / sizeof(FREQS[0]);

uint16_t forcedFreq = 0;  // 0 = auto cycle
uint8_t  freqIndex  = 0;

void beep(uint16_t freqHz, uint16_t durationMs) {
  digitalWrite(LEDPIN, HIGH);
  Serial.print("Beep ");
  Serial.print(freqHz);
  Serial.println(" Hz");
  tone(BUZZERPIN, freqHz);
  delay(durationMs);
  noTone(BUZZERPIN);
  digitalWrite(BUZZERPIN, LOW);
  digitalWrite(LEDPIN, LOW);
}

void setup() {
  pinMode(BUZZERPIN, OUTPUT);
  digitalWrite(BUZZERPIN, LOW);
  pinMode(LEDPIN, OUTPUT);
  digitalWrite(LEDPIN, LOW);

  Serial.begin(9600);
  delay(1500);
  Serial.println("=== BuzzerPassive_test ===");
  Serial.println("Pin 11, passive piezo, tone()");
  Serial.println("Enter a freq (Hz) to fix it, 0 for auto cycle");

  // 3 consecutive beeps at start-up (4 kHz)
  for (int i = 0; i < 3; i++) {
    beep(4000, 250);
    delay(150);
  }
  delay(500);
}

void loop() {
  if (Serial.available() > 0) {
    long v = Serial.parseInt();
    while (Serial.available() > 0) {
      (void)Serial.read();
    }
    if (v <= 0) {
      forcedFreq = 0;
      Serial.println("Auto cycle");
    } else {
      forcedFreq = (uint16_t)v;
      Serial.print("Fixed freq: ");
      Serial.println(forcedFreq);
    }
  }

  uint16_t f = forcedFreq ? forcedFreq : FREQS[freqIndex];
  beep(f, 300);

  if (!forcedFreq) {
    freqIndex = (freqIndex + 1) % NFREQS;
  }

  delay(700);
}
