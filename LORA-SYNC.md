# Synchronisation LoRa Linkit ↔ Feather M0

Documentation des modifications apportées dans la branche **LORA-sync** pour coupler un **Linkit Core rev 3.2** (nRF52840) à une **Adafruit Feather M0 RFM96** (LoRa 433 MHz SF12) via I2C et une ligne de réveil GPIO.

**Version firmware Linkit :** `v3.4.6-lora-sync` (recompiler après chaque changement)  
**Artefact DFU :** `ports/nrf52840/build/CORE/LinkIt_CORE_board_dfu.zip`

Pour flasher le Linkit, voir [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md).

> **Important :** le Linkit et la Feather émetteur doivent être flashés **ensemble** lors des mises à jour de protocole I2C/ACK.

---

## Sommaire

1. [Contexte et objectifs](#1-contexte-et-objectifs)
2. [Architecture](#2-architecture)
3. [Câblage](#3-câblage)
4. [Historique des modifications firmware](#4-historique-des-modifications-firmware)
5. [État actuel — Linkit Core](#5-état-actuel--linkit-core)
6. [État actuel — Feather émetteur](#6-état-actuel--feather-émetteur)
7. [État actuel — Récepteur LoRa](#7-état-actuel--récepteur-lora)
8. [Protocoles et chronologie](#8-protocoles-et-chronologie)
9. [Veille et autonomie Feather](#9-veille-et-autonomie-feather)
10. [Tests terrain](#10-tests-terrain)
11. [Axes d'amélioration](#11-axes-damélioration)
12. [Compilation et flash](#12-compilation-et-flash)
13. [Index des fichiers modifiés](#13-index-des-fichiers-modifiés)

---

## 1) Contexte et objectifs

Application : balise tortue marine avec détachement, flottison et récupération en mer.

| Besoin | Solution retenue |
|---|---|
| Suivi GPS Argos + relais LoRa de proximité | Linkit acquiert le GPS (~10 min) ; Feather relaie en LoRa |
| Récupération en mer sans nouveau fix GPS | Ping LoRa **toutes les 10 min** avec la **dernière position connue** |
| Autonomie Feather | Veille profonde MCU + `rf95.sleep()` entre émissions |
| Sync au démarrage | Feather attend le **premier fix I2C** avant le cycle normal |
| Pas de capteur d'immersion | GPS et Argos tournent en continu |
| Robustesse | Retry I2C prolongé, ACK bidirectionnel, wake GPIO, fallback PA Argos |

---

## 2) Architecture

```
┌─────────────────────┐     I2C TWIM0 (J5)   ┌──────────────────────┐
│  Linkit Core 3.2    │  SDA P1.14 / SCL P1.13│  Feather M0 RFM96    │
│  (nRF52840)         │◄────────────────────►│  esclave @ 0x42      │
│                     │                       │                      │
│  GPSService         │  Wake GPIO            │  LoraSender.ino      │
│  LoraBridgeService  │  J5 EXT1_GPIO3 ──────►│  pin 5 (WAKE_PIN)    │
│  (P1.01)            │  (HIGH = actif)       │                      │
└─────────────────────┘                       └──────────┬───────────┘
                                                         │ LoRa 434 MHz SF12
                                                         ▼
                                              ┌──────────────────────┐
                                              │ LoraReceiver_piezo   │
                                              │ (TFT + piezo)        │
                                              └──────────────────────┘
```

**Chaîne de données (état actuel) :**

1. Linkit : acquisition GPS (~10 min) → événement `GNSS_SENSOR / SERVICE_LOG_UPDATED`.
2. `LoraBridgeService` : même trame I2C 21 octets envoyée après **deux bursts Argos consécutifs** ; poll ACK **`0x02`** à chaque copie.
3. Feather : cache + flash → **TX LoRa `[NEW]` immédiate** (token `N`) à chaque copie ; ACK **`0x02`** dès réception du fix.
4. Entre deux fixes Linkit : pings LoRa **`[PING]`** (token `R`) toutes les 10 min avec position cache.
5. Récepteur : affichage position, `[NEW]`/`[PING]`, âge fix, tension batterie émetteur.

---

## 3) Câblage

### I2C (bus externe Linkit = TWIM0, connecteur J5)

| Signal | Feather M0 | Linkit Core |
|---|---|---|
| SDA | pin 20 | J5 **EXT1_GPIO1** (nRF **P1.14**) |
| SCL | pin 21 | J5 **EXT1_GPIO2** (nRF **P1.13**) |
| GND | GND | GND commun |

> Pull-ups : le driver TWIM active les pull-ups internes du nRF (~13 kΩ) sur
> SDA/SCL. Si les fronts sont trop mous à 400 kHz (fils longs), ajouter
> 4,7 kΩ vers 3V3 sur chaque ligne.
>
> Historique : la Feather était sur TWIM1 (P0.27/P0.15, empreinte MS5803),
> bus partagé avec le DAC Argos MCP4716 et le BMX160 → déplacée sur TWIM0
> pour isoler électriquement le PA Argos (glitches I2C / error_code=31).

### Réveil GPIO

| Signal | Linkit | Feather |
|---|---|---|
| Wake | J5 **EXT1_GPIO3** (nRF **P1.01**) | pin **5** (`WAKE_PIN`) |
| Repos | LOW | pull-down interne |
| Actif | HIGH **juste avant le transfert I2C** (asserté par `LoraBridgeService`, plus pendant toute l'acquisition GPS) | sortie deep sleep, I2C actif |

> `EXT1_GPIO3` était prévu pour une LED externe optionnelle sur J5 ; réaffecté au réveil LoRa.

### Bus I2C — rappel

| Bus | Broches | Usage |
|---|---|---|
| **TWIM0** | SCL P1.13, SDA P1.14 (J5 GPIO1/2) | **Feather LoRa `@ 0x42`** (+ empreintes capteurs externes) |
| **TWIM1** | SCL P0.15, SDA P0.27 | MCP4716 (PA Argos), BMX160 — isolés de la Feather |

### LoRa

- Fréquence : **434,0 MHz**
- Paramètres : **SF12, BW 62,5 kHz, CR 4/8**, TX power 20 dBm

---

## 4) Historique des modifications firmware

Chronologie des évolutions sur cette branche (du plus ancien au plus récent).

### Phase 1 — Pont LoRa initial

| Composant | Modification |
|---|---|
| **Linkit BSP** | `LORA_WAKE_PIN` sur GPIO3 (P1.01) ; TWIM0 réactivé ; GPIO1/2 retirés de l'enum GPIO |
| **Linkit** | Nouveau `lora_wake` + `LoraBridgeService` (I2C → Feather `@ 0x42`) |
| **Linkit GPS** | `lora_wake_assert()` au démarrage de chaque acquisition |
| **Feather** | Esclave I2C, ping 10 min, wake GPIO, persistance flash SAMD21 native |
| **Récepteur** | Tokens `N`/`R`, affichage batterie, parsing tolérant |

Protocole initial Linkit : succès I2C si write OK (sans lecture ACK stricte).

### Phase 2 — Protocole ACK I2C

| Composant | Modification |
|---|---|
| **Feather** | `requestEvent()` renvoie 1 octet ACK (`0x01`/`0x02`/`0x03`) |
| **Linkit** | Retry write + read ACK ; succès si ACK ≥ `0x02` |
| **Feather** | Suppression de tous les `Serial.print` (autonomie) |

### Phase 3 — Robustesse Argos (MCP4716)

| Composant | Modification |
|---|---|
| **Linkit** | `artic_sat/pa_driver.cpp` : retries I2C MCP4716 (5 × 20 ms) |
| **Linkit** | Fallback runtime **MCP4716 → RFPA133** (GPIO) au lieu de `ErrorState` → arrêt carte |
| **Linkit** | `PADriver::set_output_power()` attrape les exceptions résiduelles |

**Contexte :** erreur intermittente `NrfI2C::write(1,60,3)` / `error_code=31` observée **avant** les modifs LoRa (logs `file.csv`, `file3.csv`). Le MCP4716 reste sur TWIM1 ; le fallback évite l'arrêt fatal, pas la cause racine du glitch I2C.

### Phase 4 — Synchronisation LoRa / I2C (actuelle)

Problème observé en test (`file.csv`, 16/06) : Linkit GPS + I2C OK, mais récepteur souvent en `[PING]` avec fix vieux de 20–30 min.

| Composant | Modification |
|---|---|
| **Feather** | TX LoRa **`[NEW]` immédiate** dans `processReceivedFrame()` (plus via `freshFixPending` différé) |
| **Feather** | Resync `lastLoRaPingMs` à chaque fix I2C |
| **Feather** | `loadFixFromFlash()` : `lastFixMillis = effectiveMillis()` (plus `0` → age aberrant au boot) |
| **Linkit** | Succès I2C **uniquement si ACK = `0x03`** (TX LoRa terminée) |
| **Linkit** | Poll intelligent : si ACK `0x02`, relire sans réécrire la trame ; réécriture seulement si ACK `0x01` |
| **Linkit** | Délai post-write porté à **100 ms** (SF12 ≈ 1–2 s de TX) |

**Les deux firmwares doivent être mis à jour ensemble** pour la phase 4.

### Phase 5 — Robustesse async, autonomie et âge fiable (actuelle)

| Composant | Modification |
|---|---|
| **Linkit** | Envoi I2C **non bloquant** : `LoraBridgeService` poste des tâches `tx_step()` au `Scheduler` (1 tentative + replanification) au lieu d'une boucle bloquante → **Argos n'est plus gelé** si la Feather est injoignable |
| **Linkit** | Budget de retry réduit : `kMaxTxAttempts` 240 → **25** (≈15 s répartis en arrière-plan), abandon propre ensuite |
| **Linkit** | `lora_wake_assert()` déplacé du démarrage GPS vers `start_tx()` (**juste avant l'envoi I2C**) → la Feather n'est plus tenue éveillée pendant toute l'acquisition GPS |
| **Linkit** | Trame I2C : champ `altitude` **réaffecté en `gpsEpoch`** (epoch UTC du fix) ; `0` si l'heure n'est pas connue |
| **Feather** | ACK `0x03` **verrouillé après `waitPacketSent()`** (fix frais) et conservé jusqu'à la trame suivante (avant : `0x03` pendant la TX puis retour `0x02` — sémantique inversée) |
| **Feather** | Âge calculé à partir de `gpsEpoch` + ancrage d'horloge ; après un reset Feather, âge **`A-` (inconnu)** tant qu'une nouvelle trame n'a pas ré-ancré l'horloge |
| **Feather** | `WAKE_HOLD_MS` 120 s → **5 s** + deep sleep immédiat dès la TX `[NEW]` terminée si `WAKE_PIN == LOW` |
| **PA Argos** | `mcp4716_i2c_write` : `catch (...)` (avale toute exception) + **compteur de fallback RFPA133** loggé (diagnostic perte de portée) |

**Audit `error_code=31` :** tous les accès I2C MCP4716 passent par `mcp4716_i2c_write` (qui n'émet plus aucune exception) et le constructeur `MCP47X6` est capturé dans `PADriver()`. Aucun `I2C_COMMS_ERROR` ne peut donc remonter jusqu'au `catch (ErrorCode)` de `main.cpp` (qui déclenchait `ErrorState → OffState`). Le crash de `file3.csv` est attribué à un firmware antérieur à la phase 3.

**Les deux firmwares doivent être mis à jour ensemble** (changement de trame et de sémantique ACK).

### Phase 6 — Succès I2C sur ACK `0x02` (retrait du `0x03`)

Analyse `file4.csv` (~34 h, 17–18/06) : exiger **`0x03`** provoquait des retries inutiles sur ACK **`0x02`** (fix déjà en cache), ~4000 WARN flash, **~44 WDT resets** Linkit, alors que les messages LoRa `[NEW]` étaient bien reçus.

| Composant | Modification |
|---|---|
| **Linkit** | Succès I2C si **ACK ≥ `0x02`** (fix en cache Feather) ; `lora_wake_deassert()` dès succès |
| **Feather** | Suppression de l'ACK **`0x03`** et du latch post-`waitPacketSent()` ; protocole **`0x01`/`0x02` uniquement** |
| **Feather** | Deep sleep immédiat après TX `[NEW]` si `WAKE_PIN == LOW` (inchangé) |

**Les deux firmwares doivent être mis à jour ensemble** (retrait du critère `0x03` côté Linkit).

### Phase 7 — Fiabilité du lien LoRa (pertes de trames récepteur)

Constat terrain (11/08) : âges affichés de **20–30 min** sur le récepteur alors que le log Linkit montre 100 % des fixes livrés en I2C (ACK `0x02`, tentative 1) toutes les ~10 min. Conclusion : **des trames LoRa se perdent entre la Feather et le récepteur** (2–3 `[NEW]` consécutifs manqués). Deux causes visées :

| Composant | Modification | Cause traitée |
|---|---|---|
| **Récepteur** | Masquage **NVIC** de l'EIC (`NVIC_DisableIRQ(EIC_IRQn)`) autour de chaque tranche de dessin TFT (`serviceDisplay`) et de la lecture RSSI directe (`checkRSSIContinuous`) : l'ISR radio (RxDone, qui lit la FIFO via SPI) est différée au lieu de corrompre le bus. ~~`SPI.usingInterrupt(pin)`~~ retiré : selon la version du core SAMD il masque `(1 << pin)` au lieu de `(1 << ligne_EIC)` (pin 3 = EXTINT 9) → aucune protection, confirmé en test (`rxBad` incrémenté, `rxGood=0`, `RSSI(pkt)=0`) | Contention SPI TFT/radio → erreurs CRC |
| **Feather** | ~~Ré-émission unique de chaque `[NEW]` après 45 s~~ (retirée en phase 8, remplacée par la synchronisation Argos côté Linkit) | Perte RF ponctuelle (~6 s d'antenne par trame à SF12) |
| **Récepteur** | Compteur **`Rejets`** (`rf95.rxBad()`) affiché à côté de `Paquets` sur le TFT (rouge si > 0) | Diagnostic terrain sans câble série |

Duty cycle (deux copies par cycle) : 2 trames × ~6 s par 10 min ≈ **2 %**, sous la limite de 10 % de la bande 433,05–434,79 MHz.

**Interprétation du compteur `Rejets` :** s'il grimpe aux moments des pertes → paquets arrivés mais corrompus (contention SPI résiduelle ou signal très dégradé) ; s'il reste à 0 pendant une perte → la trame n'est jamais arrivée à la radio (portée/obstacle, ou TX manquée côté Feather).

**Interférence Argos (constat banc, 11/08 soir) :** le Linkit émet un burst Argos **~401 MHz / 350 mW toutes les ~60 s** (`ArgosTxService::process_gnss_burst`). À courte distance, ce burst aveugle le front-end du récepteur LoRa (~1 s sur les ~6 s d'antenne d'une trame SF12) → trame perdue sans RxDone (burst sur l'en-tête) ou rejetée en CRC (burst en cours de paquet). Le cycle GPS (~600 s) étant un multiple du période burst (~60 s), l'alignement de phase persiste plusieurs cycles → pertes groupées (explique les trous de 20-30 min du test terrain à courte distance). Confirmé au banc : pertes aléatoirement sur la 1ʳᵉ TX ou la ré-émission, jamais les deux. → Résolu en phase 8 par synchronisation sur le calendrier Argos.

### Phase 8 — Deux TX LoRa synchronisées sur deux bursts Argos

Contraintes : pas de voie retour récepteur→émetteur et pertes CRC ponctuelles. Solution : **c'est le Linkit qui choisit les instants d'émission**, puisqu'il connaît son propre calendrier Argos, et demande deux copies dans deux fenêtres calmes distinctes.

| Composant | Modification |
|---|---|
| **Linkit** | `LoraBridgeService::start_tx()` arme `kCopiesPerFrame = 2`. Chaque copie attend un **`SERVICE_INACTIVE` de `ARGOS_TX`** différent avant `launch_tx()` |
| **Linkit** | Après l'ACK de la première copie, la même trame est remise en attente jusqu'à la fin du burst Argos suivant |
| **Linkit** | Garde-fou `kArgosQuietTimeoutMs = 75 s` appliqué séparément à chaque copie : si Argos n'émet pas, la copie est forcée |
| **Linkit** | Le wake GPIO n'est asserté qu'au `launch_tx()` : la Feather dort pendant l'attente (≤ 60 s) |
| **Feather** | Aucune minuterie de répétition locale : chaque écriture I2C déclenche immédiatement une TX, et le Linkit orchestre les deux copies |

Latence : première copie ≤ ~60 s après le fix, seconde copie après le burst suivant (~60 s plus tard). L'âge affiché reste exact via `gpsEpoch`. Les pings autonomes `R` restent non synchronisés.

**Les deux firmwares doivent être mis à jour ensemble** (sinon : double émission ou émission non synchronisée).

---

## 5) État actuel — Linkit Core

### 5.1 BSP — `ports/nrf52840/bsp/gentracker_v1.0/`

| Élément | Détail |
|---|---|
| `LORA_WAKE_PIN` | `GPIO_EXT1_GPIO3` (P1.01) |
| Wake au boot | LOW via `GPIOPins::initialise()` |
| TWIM0 | Activé — Feather LoRa sur J5 (P1.13/P1.14) |
| TWIM1 | MCP4716 + capteurs onboard (isolés de la Feather) |

### 5.2 Services LoRa

**`lora_wake.hpp` / `lora_wake.cpp`**

```cpp
void lora_wake_assert();    // GPIO HIGH
void lora_wake_deassert();  // GPIO LOW
```

**`gps_service.cpp`** — n'assert plus le wake (déplacé vers `LoraBridgeService`, phase 5).

**`lora_bridge_service.cpp`** — déclenché sur `GNSS_SENSOR / SERVICE_LOG_UPDATED` ; `lora_wake_assert()` juste avant l'envoi I2C, envoi **non bloquant** via le `Scheduler`.

| Paramètre | Valeur |
|---|---|
| Bus / adresse | TWIM0 (J5 EXT1 GPIO1/2) / `0x42` |
| Trame | 21 octets, header `0xAA` |
| Envoi | **non bloquant, sans aucun `delay`** (tâches postées au `Scheduler`) |
| Retry max | **25** tentatives × ~600 ms ≈ **15 s** (en arrière-plan) |
| Délai 1ʳᵉ tentative | **150 ms** (laisse la Feather sortir de deep sleep) |
| Délai post-write | **100 ms** (porté par le Scheduler, pas par un `delay`) |
| **Succès** | **ACK ≥ `0x02`** (fix en cache) |

**Séquence d'envoi (asynchrone, deux phases planifiées) :**

1. `start_tx()` : construit la trame (avec `gpsEpoch`), arme deux copies et attend la prochaine fin de burst Argos.
2. `launch_tx()` : assert le wake puis poste `tx_step()` à +150 ms.
3. `tx_step()` (phase écriture) : write 21 octets (si pas écrit ou ACK `0x01`), puis **planifie** `tx_read_ack()` à +100 ms et rend la main — **aucun `delay` bloquant**.
4. `tx_read_ack()` (phase lecture) : read ACK. Si **`0x02`** → `lora_wake_deassert()`, puis remet la seconde copie en attente du burst Argos suivant.
5. Sinon, si tentatives restantes → re-poste `tx_step()` à +500 ms ; sinon abandon de cette copie, wake LOW, puis attente de la fenêtre de la copie suivante.

### 5.3 Driver PA Argos — `artic_sat/pa_driver.cpp`

| Comportement | Détail |
|---|---|
| Boot | Tentative MCP4716 ; si absent → RFPA133 permanent |
| Runtime | Retries I2C sur MCP4716 ; échec → fallback RFPA133 **sans arrêt carte** |
| Log | `WARN MCP47X6: I2C write failed…` / `RFPA133 fallback` |

Le gain PA peut être **approximatif** lors d'un fallback (4 paliers GPIO vs DAC calibré).

### 5.4 Trame I2C (21 octets)

| Offset | Champ | Type | Description |
|---|---|---|---|
| 0 | header | uint8 | `0xAA` |
| 1 | valid | uint8 | `1` = fix valide |
| 2–5 | lat | int32 | Degrés × 10⁷ |
| 6–9 | lon | int32 | Degrés × 10⁷ |
| 10–13 | gpsEpoch | uint32 | Epoch UTC du fix (s) ; `0` = heure inconnue |
| 14–17 | hAcc | uint32 | Précision horizontale mm |
| 18 | numSV | uint8 | Satellites visibles |
| 19 | fixType | uint8 | Type de fix GNSS |
| 20 | checksum | uint8 | XOR octets 0–18 |

---

## 6) État actuel — Feather émetteur

**Fichier :** `linkit-lora/LoraSender/LoraSender.ino`

### Comportement

| Fonctionnalité | Implémentation |
|---|---|
| Esclave I2C | `@ 0x42`, 400 kHz |
| Fix I2C reçu | Cache + flash + **`transmitPosition(true)` immédiat** (token `N`) — deux écritures I2C par cycle, après deux bursts Argos consécutifs |
| Ping périodique | `LORA_PING_MS = 10 min` → `transmitPosition(false)` (token `R`) |
| Boot | Attente illimitée du premier fix I2C |
| ACK | `0x01` prêt / **`0x02` fix en cache** (critère succès Linkit) |
| Âge | Calculé via `gpsEpoch` + ancrage d'horloge ; **`A-` (inconnu) après un reset** tant qu'aucune nouvelle trame I2C n'a ré-ancré l'horloge |
| Flash | NVMCTRL @ `0x3DF00`, magic `GPS1` ; `clockKnown = false` au load |
| Veille radio | `rf95.sleep()` après chaque TX |
| Veille MCU | `LowPower.sleep()` entre pings si wake LOW |
| Maintien éveillé | `WAKE_HOLD_MS = 5 s` + deep sleep immédiat dès TX `[NEW]` finie si `WAKE_PIN == LOW` (voir §9) |
| Série | Désactivée |

### Boucle `loop` (simplifiée)

1. `processReceivedFrame()` — peut déclencher TX `[NEW]` + ACK `0x02`
2. Si boot sans fix → idle I2C
3. Si ping dû → TX `[PING]`
4. Si `!stayAwake` → deep sleep jusqu'au prochain ping (`msUntilNextPing()`)
5. Sinon → `idleWithI2c()`

### Message LoRa

```
#<count> N|R <lat>,<lon> SV<n> F<fix> A<age_s> <volt>
```

| Token | Signification |
|---|---|
| **N** | Nouveau fix reçu par I2C (TX immédiate) |
| **R** | Ping périodique avec position cache |
| **A** | Âge du fix en secondes, calculé via `gpsEpoch` (`A-` si l'horloge n'est pas ancrée, ex. après un reset Feather) |

### Dépendances Arduino

- RadioHead (`RH_RF95`)
- Adafruit SleepyDog
- Arduino Low Power
- Carte : **Adafruit Feather M0**

---

## 7) État actuel — Récepteur LoRa

**Fichier :** `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino`

**Interface (v2.2, en anglais)** — trois zones étiquetées, de haut en bas :

| Zone | Contenu |
|---|---|
| En-tête | Titre, `Pkt` / `Rej` (`rf95.rxBad()`, rouge si > 0) en taille 2, fréquence + config modem |
| Signal | RSSI / SNR (taille 2), Best/Worst, symbole de tendance à droite |
| **LAST GPS FIX** | Coordonnées en **taille 3, noir sur bandeau blanc** (info prioritaire), `Age` (orange si > 600 s) + SV + type de fix (taille 2) |
| **LAST MSG** | Type `[NEW]` (vert) / `[PING]` (jaune), `Rx … ago` (**rouge si > 660 s** = lien radio perdu, ping attendu toutes les 10 min) + batterie TX (taille 2) |
| Bas d'écran | Statut (taille 2 : `SEARCHING…` / `MESSAGE RECEIVED` / `NO SIGNAL`), Live RSSI, graphe RSSI |

Pas de gris sur fond noir (illisible) : tout le texte secondaire est en blanc, les étiquettes de zone en cyan.

L'âge du fix et l'âge du dernier message sont rafraîchis chaque seconde. La distinction est importante : un **fix vieux** avec un **message récent** = le lien radio va bien mais l'émetteur n'a pas de fix frais ; un **message vieux** = trames LoRa perdues ou émetteur muet.

**Anti-contention SPI (phase 7) :** masquage NVIC de l'EIC autour de chaque tranche TFT (`serviceDisplay`) et de la lecture RSSI directe — l'IRQ RxDone de RadioHead (qui lit la FIFO radio en ISR sur le même bus SPI) est différée de ~25 ms max au lieu de corrompre le transfert ; le front DIO0 reste latché, aucun paquet perdu. `SPI.usingInterrupt(pin)` est inopérant sur ce core SAMD (masque la mauvaise ligne EIC).

---

## 8) Protocoles et chronologie

### ACK I2C

| Octet | Signification côté Feather |
|---|---|
| `0x01` | Prête, pas de fix en cache |
| `0x02` | **Fix en cache** (critère succès Linkit ; TX LoRa `[NEW]` lancée en parallèle) |

### Chronologie type (firmware actuel)

```
Linkit                          Feather
  │                               │
  ├─ … acquisition GPS …          │ deep sleep (~10 min)
  ├─ fix → start_tx (trame en     │
  │   attente, Feather dort)      │
  ├─ … burst Argos (~401 MHz) …   │
  ├─ fin de burst (SERVICE_       │
  │   INACTIVE) → launch_tx       │
  ├─ lora_wake_assert ────────────►│ réveil GPIO (HIGH)
  ├─ tx_step: write 21 octets ───►│ receiveEvent → processReceivedFrame
  │   (non bloquant, +150 ms)     ├─ TX LoRa [NEW] (~1–2 s SF12)
  ├─ tx_read_ack: read ACK ◄───────┤ 0x02 (fix en cache)
  │   (planifié +100 ms / +500 ms) │
  ├─ ACK=0x02 → succès            │
  ├─ lora_wake_deassert (LOW)     │
  │                               ├─ deep sleep immédiat (WAKE LOW)*
  ├─ … burst Argos suivant …      │
  ├─ fin de burst → copie 2       │
  ├─ wake + même trame I2C ──────►├─ deuxième TX LoRa [NEW]
  ├─ ACK=0x02 puis wake LOW       ├─ deep sleep immédiat
  │                               ├─ ping [PING] si timer 10 min
  └─ prochain cycle GPS …         └─ réveil GPIO → [NEW] …
```

\* Voir §9 — `WAKE_HOLD_MS` réduit à 5 s ; deep sleep immédiat dès la TX `[NEW]` finie si `WAKE_PIN == LOW`.

---

## 9) Veille et autonomie Feather

### Deux niveaux de veille

| Niveau | Mécanisme | Quand |
|---|---|---|
| **Radio LoRa** | `rf95.sleep()` | Après **chaque** TX |
| **MCU (deep sleep)** | `LowPower.sleep()` + `Wire.end()` | Si wake LOW et hors fenêtre `stayAwake` |

### Conditions `stayAwake` (pas de deep sleep)

- `WAKE_PIN == HIGH` (Linkit en transfert I2C)
- `millis() < awakeUntilMs` (**5 s** après réveil GPIO ou réception I2C)
- Boot en attente du premier fix

### Rôle des 5 s (`WAKE_HOLD_MS`)

Marge **logicielle** minimale : couvrir la fin du traitement I2C + TX LoRa. Après une TX `[NEW]`, si le Linkit a déjà relâché le GPIO (`WAKE_PIN == LOW`), la Feather pose `awakeUntilMs = millis()` et peut **deep sleep immédiatement** (phase 5). Le réveil GPIO étant désormais asserté juste avant l'envoi (et non pendant toute l'acquisition GPS), la Feather n'est plus tenue éveillée ~10 min/cycle → autonomie nettement améliorée.

### Entre deux cycles GPS (~10 min)

Typiquement : la Feather dort en deep sleep ; le Linkit assert le wake juste avant l'envoi → TX `[NEW]` → wake LOW → **deep sleep immédiat** jusqu'au ping `[PING]` ou prochain wake GPS. La radio LoRa dort en permanence hors TX.

### Sans le fil de réveil (robustesse, §11)

Si le fil GPIO est rompu, la Feather se réveille quand même sur son **timer de ping** (`LowPower.sleep(sleepMs)`) et ouvre une fenêtre I2C de ~5 s (`enterDeepSleep` pose `awakeUntilMs = millis() + 5000`). Un fix coïncidant avec cette fenêtre est capté ; sinon, les pings continuent avec la **dernière position en cache**. Côté Linkit, l'envoi étant non bloquant, un transfert manqué n'impacte jamais Argos.

---

## 10) Tests terrain

| Fichier | Durée / contexte | Observations |
|---|---|---|
| `file2.csv` | ~55 h extérieur | I2C 100 % OK ; GPS ~10 min ; Argos ~1/min |
| `file.csv` (court) | Session 10/06 | LoRa + Argos OK ~19 min puis erreur MCP4716 → arrêt (avant fallback PA) |
| `file3.csv` | 1er fix post-flash | LoRa I2C ACK `0x03` OK ; erreur MCP4716 au 1er Argos |
| `file.csv` (long) | 16/06, ~3 h | GPS + I2C OK chaque cycle ; mix ACK `0x02`/`0x03` ; récepteur `[PING]` vieux **avant** phase 4 |

**Validation post phase 4 :** vérifier sur le récepteur des `[NEW]` avec **`A` ≈ 0–5 s** à chaque cycle GPS Linkit, et des `[PING]` avec age ≤ ~10 min entre deux `[NEW]`.

---

## 11) Axes d'amélioration

### Priorité haute — autonomie et synchronisation

| Axe | Description | Bénéfice |
|---|---|---|
| ✅ **Rendormir après succès I2C** | *(Fait — phases 5–6)* `WAKE_HOLD_MS` 120 s → 5 s + deep sleep immédiat dès TX `[NEW]` finie et `WAKE_PIN == LOW` | Autonomie Feather significativement meilleure |
| ✅ **Envoi I2C non bloquant** | *(Fait — phase 5)* `tx_step()` postées au Scheduler ; Argos jamais gelé | Robustesse mission (premier repérage Argos) |
| **Flasher Linkit + Feather ensemble** | Après toute modif protocole | Cohérence ACK `0x01`/`0x02` |

### Priorité moyenne — robustesse

| Axe | Description | Bénéfice |
|---|---|---|
| ✅ **Feather sur TWIM0 (J5 GPIO1/2)** | *(Fait — `kI2cBus=0`, recâblage SDA→EXT1_GPIO1, SCL→EXT1_GPIO2)* MCP4716 seul maître d'œuvre sur TWIM1 | Isolation électrique du PA Argos |
| **Diagnostiquer MCP4716** | Scope / scan I2C ; corrélation avec TX Argos RF | Réduire fréquence fallback RFPA133 |
| **Aligner timers GPS et LoRa** | Resync ping sur fix I2C (partiellement fait) ou ping dérivé du wake GPS | Réduire les `[PING]` avec age élevé |
| ✅ **Wake asserté juste avant l'envoi** | *(Fait — phase 5)* `lora_wake_assert()` dans `start_tx()` (plus au démarrage GPS) ; `deassert` après ACK **`0x02`** | Autonomie Feather + `WAKE_HOLD_MS` réduit |
| ✅ **Âge fiable après reset** | *(Fait — phase 5)* `gpsEpoch` dans la trame ; `A-` tant que l'horloge n'est pas ancrée | Pas de position « fraîche » trompeuse |

### Priorité basse — confort et maintenance

| Axe | Description | Bénéfice |
|---|---|---|
| **Log série optionnel** | `#define DEBUG_SERIAL` pour bench | Debug sans reflash permanent |
| **Compteur stats Feather** | Stocker nb TX N/R, échecs LoRa en flash | Diagnostic post-mission |
| **Récepteur** | Afficher SNR + qualité lien par `[NEW]`/`[PING]` | Validation radio terrain |
| **Doc `LORA-SYNC.md`** | Tenir à jour à chaque phase (ce document) | Traçabilité |

### Non retenu / écarté

| Idée | Raison |
|---|---|
| Wake sur GPIO1/GPIO2 (TWIM0) | Conflit avec bus capteurs J5 |
| Déplacer MCP4716 sur TWIM0 | Impossible sans modif PCB |
| `FlashStorage.h` (core Zero) | Non disponible sur core Adafruit M0 ; flash NVMCTRL native utilisée |

---

## 12) Compilation et flash

### Linkit Core

Voir [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md).

```powershell
docker build -t linkit-builder .
docker run --rm -v "${PWD}:/usr/src/app" -w /usr/src/app linkit-builder bash -lc `
  "mkdir -p ports/nrf52840/build/CORE && cd ports/nrf52840/build/CORE && `
   echo 'v3.4.6-lora-sync' > TAG_NAME && `
   cmake -DCMAKE_TOOLCHAIN_FILE=../../toolchain_arm_gcc_nrf52.cmake `
         -DDEBUG_LEVEL=4 -DBOARD=LINKIT -DCMAKE_BUILD_TYPE=Release -DMODEL=CORE ../.. && `
   make -j4"
```

Artefact : `ports/nrf52840/build/CORE/LinkIt_CORE_board_dfu.zip`

### Feather émetteur / récepteur

1. Arduino IDE → **Adafruit Feather M0**
2. Émetteur : `linkit-lora/LoraSender/LoraSender.ino`
3. Récepteur : `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino`
4. Libs : RadioHead, Adafruit SleepyDog, Arduino Low Power

---

## 13) Index des fichiers modifiés

| Fichier | Rôle |
|---|---|
| `ports/nrf52840/bsp/gentracker_v1.0/bsp.hpp` | `LORA_WAKE_PIN`, enum GPIO, bus I2C |
| `ports/nrf52840/bsp/gentracker_v1.0/bsp.cpp` | Init GPIO wake, TWIM0/1 |
| `ports/nrf52840/bsp/gentracker_v1.0/sdk_config.h` | `NRFX_TWIM0_ENABLED` |
| `ports/nrf52840/core/hardware/nrf_gpio.cpp` | Wake LOW au boot |
| `core/services/lora_wake.hpp` | API wake |
| `ports/nrf52840/core/services/lora_wake.cpp` | Implémentation wake |
| `core/services/gps_service.cpp` | Wake au démarrage GPS |
| `core/services/lora_bridge_service.hpp/.cpp` | Pont I2C **non bloquant** (Scheduler), `gpsEpoch`, wake juste avant l'envoi, succès ACK **`0x02`** |
| `ports/nrf52840/core/hardware/artic_sat/pa_driver.cpp/.hpp` | Fallback MCP4716 → RFPA133 (`catch (...)`, compteur de fallback) |
| `ports/nrf52840/main.cpp` | Enregistrement `LoraBridgeService` |
| `ports/nrf52840/CMakeLists.txt` | Source `lora_wake.cpp` |
| `linkit-lora/LoraSender/LoraSender.ino` | Émetteur : I2C, LoRa, flash, veille |
| `linkit-lora/LoraReceiver_piezo/LoraReceiver_piezo.ino` | Affichage N/R, batterie, age |

---

*Dernière mise à jour : juin 2026 (phase 6) — branche CLS-Argos-Linkit-CORE-LORA-sync.*
