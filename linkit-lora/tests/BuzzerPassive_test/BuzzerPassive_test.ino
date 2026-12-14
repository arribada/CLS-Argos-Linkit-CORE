// Test isolé buzzer piezo PASSIF — Adafruit Feather M0 (même pin que LoraReceiver_piezo).
//
// Câblage :
//   - Signal piezo -> pin 11 (BUZZERPIN)
//   - Autre broche piezo -> GND
//   - Piezo passif (pas d'électronique intégrée / pas de Matek RC)
//
// Comportement :
//   1) 3 bips à 4 kHz au boot
//   2) puis boucle : bip 300 ms toutes les 1 s, fréquence cyclée
//   3) LED 13 clignote à chaque bip (preuve que le sketch tourne)
//
// Serial 9600 : affiche la fréquence en cours.
// Envoyer un nombre (ex. 2700) + Enter pour forcer une fréquence fixe.

#define BUZZERPIN 11
#define LEDPIN    13

static const uint16_t FREQS[] = { 2000, 2700, 3000, 3500, 4000, 4500 };
static const uint8_t  NFREQS  = sizeof(FREQS) / sizeof(FREQS[0]);

uint16_t forcedFreq = 0;  // 0 = cycle auto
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
  Serial.println("Pin 11, piezo passif, tone()");
  Serial.println("Entrer une freq (Hz) pour la fixer, 0 pour cycle auto");

  // 3 bips consécutifs au démarrage (4 kHz)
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
      Serial.println("Cycle auto");
    } else {
      forcedFreq = (uint16_t)v;
      Serial.print("Freq fixee: ");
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
