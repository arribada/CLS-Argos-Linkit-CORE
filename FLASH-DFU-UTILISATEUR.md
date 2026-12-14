# Flash du firmware Linkit Core — guide utilisateur (DFU USB)

Ce document s’adresse aux personnes qui reçoivent un **firmware déjà compilé** sous forme d’archive ZIP, sans accès au dépôt source ni à Docker.

La méthode décrite ici met à jour **uniquement l’application** via le bootloader USB DFU. Elle **préserve la calibration Argos** réalisée en usine (contrairement à un flash complet J-Link avec `nrfjprog --eraseall`).

> Pour compiler le firmware vous-même (développeurs), voir [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md).

---

## Sommaire

1. [Ce que vous devez recevoir](#1-ce-que-vous-devez-recevoir)
2. [Matériel requis](#2-matériel-requis)
3. [Préparer l’ordinateur](#3-préparer-lordinateur)
   - [Windows](#31-windows)
   - [macOS](#32-macos)
4. [Vérifier le paquet DFU](#4-vérifier-le-paquet-dfu)
5. [Mettre la carte en mode DFU](#5-mettre-la-carte-en-mode-dfu)
6. [Identifier le port série](#6-identifier-le-port-série)
7. [Flasher le firmware](#7-flasher-le-firmware)
8. [Vérifier le démarrage](#8-vérifier-le-démarrage)
9. [Dépannage](#9-dépannage)
10. [Avertissements importants](#10-avertissements-importants)

---

## 1) Ce que vous devez recevoir

Vous devez disposer d’**un seul fichier ZIP** : le **paquet DFU Nordic**, et non l’archive « source code » d’une release GitHub.

| Type de fichier | Exemple de nom | Usage |
|---|---|---|
| **Paquet DFU (à utiliser)** | `LinkIt_CORE_board_dfu-v3.4.6.zip` | Flash USB DFU |
| Archive source (à ne pas utiliser pour le flash) | `CLS-Argos-Linkit-CORE-3.4.6.zip` | Code source uniquement |

Selon le modèle de carte, le nom du fichier peut varier :

| Modèle | Fichier DFU typique |
|---|---|
| Linkit Core | `LinkIt_CORE_board_dfu-<version>.zip` |
| Linkit Underwater | `LinkIt_UW_board_dfu-<version>.zip` |
| Linkit Surfacebox | `LinkIt_SB_board_dfu-<version>.zip` |
| Horizon (firmware Linkit) | `LinkIt_HORIZON_board_dfu-<version>.zip` |

Taille attendue : environ **500–600 Ko**. Si le ZIP fait plusieurs dizaines de Mo, ce n’est probablement pas le bon fichier.

> **Ne décompressez pas** le ZIP avant le flash. L’outil `nrfutil` lit le paquet tel quel ; extraire les fichiers `.bin` / `.dat` à la main ne fonctionnera pas.

---

## 2) Matériel requis

| Élément | Détail |
|---|---|
| Carte | **Linkit Core** rev 3.2 (ou modèle compatible indiqué par votre fournisseur) |
| Câble | Micro-USB de **données** (pas un câble charge seul) |
| PC | Windows 10/11 **ou** macOS 11+ (Intel ou Apple Silicon) |
| Outil logiciel | `nrfutil` version **5.x ou 6.x** (branche *legacy*, voir ci-dessous) |

Optionnel pour la vérification :

- Adaptateur USB-série 3,3 V (FTDI) pour lire les traces sur le connecteur J4
- Smartphone + application GenTracker, ou l’outil [PyLinkit](https://github.com/arribada/CLS-Argos-Linkit-pylinkit) pour lire la version firmware via BLE

---

## 3) Préparer l’ordinateur

### 3.1 Windows

#### Python et `nrfutil` (legacy)

Ouvrez **PowerShell** :

```powershell
winget install -e --id Python.Python.3.11
py -3 -m pip install --upgrade pip
py -3 -m pip install "nrfutil<7"
```

Vérification :

```powershell
nrfutil version
```

La version affichée doit être **5.x** ou **6.x**. Si la commande `nrfutil dfu usb-serial` est inconnue, vous avez probablement installé `nrfutil` v7+ — voir [§9 Dépannage](#9-dépannage).

#### Pilotes USB Nordic (recommandé)

Installez les **nRF Command Line Tools** pour Windows depuis la page Nordic :

[nRF Command Line Tools — Download](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download)

Ils fournissent les pilotes nécessaires pour que le port **`nRF52 SDFU USB (COMx)`** apparaisse correctement en mode DFU.

---

### 3.2 macOS

macOS gère nativement l’interface USB CDC ; **aucun pilote Nordic séparé n’est en général nécessaire** pour le DFU USB.

#### Python et `nrfutil` (legacy)

Ouvrez **Terminal** :

```bash
# Si Python 3 n'est pas installé : installer depuis https://www.python.org/downloads/
# ou via Homebrew : brew install python@3.11

python3 -m pip install --upgrade pip
python3 -m pip install "nrfutil<7"
```

Vérification :

```bash
nrfutil version
```

La version doit être **5.x** ou **6.x**.

> Utilisez de préférence `python3 -m pip` plutôt qu’un binaire `nrfutil` téléchargé au hasard sur Internet : les versions packagées hors pip peuvent être bloquées par Gatekeeper ou incompatibles avec votre macOS.

---

## 4) Vérifier le paquet DFU

Avant de brancher la carte, confirmez que le ZIP est bien un paquet DFU Nordic.

### Windows (PowerShell)

Adaptez le chemin vers votre fichier :

```powershell
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = "C:\chemin\vers\LinkIt_CORE_board_dfu-v3.4.6.zip"
$z = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path $zip))
$z.Entries | Select-Object FullName, Length
$z.Dispose()
```

### macOS (Terminal)

```bash
unzip -l ~/Downloads/LinkIt_CORE_board_dfu-v3.4.6.zip
```

### Contenu attendu

Le ZIP doit contenir au minimum :

- `manifest.json`
- un fichier `*.bin`
- un fichier `*.dat`

Si `manifest.json` est absent, le fichier n’est **pas** un paquet DFU valide.

---

## 5) Mettre la carte en mode DFU

Procédure identique sur Windows et macOS :

1. Alimenter la carte (USB ou batterie 4,2 V sur J1).
2. **Maintenir SW1 (RESET)** enfoncé.
3. En même temps, **relier DBG à GND** sur le connecteur J4 (fil de liaison ou pince).
4. **Relâcher SW1**.
5. La LED **STATUS** doit passer au **VERT FIXE** : la carte est dans le bootloader DFU.

Si la LED ne devient pas verte fixe, répétez la séquence (parfois une deuxième tentative est nécessaire). Branchez le câble USB **directement** sur le PC, pas via un hub passif non alimenté.

---

## 6) Identifier le port série

La carte doit rester en mode DFU (LED verte fixe) pendant toute l’opération.

### Windows

1. Ouvrir le **Gestionnaire de périphériques**.
2. Section **Ports (COM et LPT)**.
3. Repérer un périphérique du type :
   - `nRF52 SDFU USB (COMx)`, ou
   - `Nordic Semiconductor ASA` (VID `1915`, PID `521F`)
4. Noter le numéro, par exemple **`COM7`**.

### macOS

Dans le Terminal :

```bash
ls /dev/tty.usbmodem*
```

Exemple de résultat : `/dev/tty.usbmodem146301`

Utilisez le chemin **complet** retourné par cette commande (il change selon la machine et le port USB).

---

## 7) Flasher le firmware

Placez-vous dans le dossier contenant le ZIP, ou indiquez le chemin complet vers le fichier `.zip`.

### Windows (PowerShell)

Remplacez `COMx` par votre port et adaptez le nom du ZIP :

```powershell
nrfutil dfu usb-serial -p COM7 -pkg .\LinkIt_CORE_board_dfu-v3.4.6.zip
```

### macOS (Terminal)

Remplacez le port et le chemin du ZIP :

```bash
nrfutil dfu usb-serial -p /dev/tty.usbmodem146301 -pkg ~/Downloads/LinkIt_CORE_board_dfu-v3.4.6.zip
```

### Déroulement

- Le transfert dure environ **10 à 20 secondes**.
- Une barre de progression atteint **100 %**.
- La carte **redémarre automatiquement** sur la nouvelle application.
- Ne débranchez pas le câble pendant le transfert.

---

## 8) Vérifier le démarrage

### Indicateurs LED (STATUS)

| Phase | Comportement typique |
|---|---|
| Bootloader / flash | BLANC fixe |
| Démarrage application | BLANC clignotant |
| Pre-Operational (~5 s) | VERT clignotant (batterie OK) ou JAUNE (batterie faible) |
| Operational | Selon la configuration (`LED_MODE`) |

### Trace série (optionnel)

Sur J4 : adaptateur FTDI 3,3 V — **DBG → RX**, **GND → GND**.

| Paramètre | Valeur |
|---|---|
| Débit | 460800 |
| Format | 8N1 |
| Contrôle de flux | désactivé |

Sous Windows : PuTTY en mode *Serial*. Sous macOS : `screen`, CoolTerm, ou équivalent.

Vous devez voir une ligne du type :

```
[INFO]  Firmware Version: v3.4.x-...
```

### Via BLE / PyLinkit (optionnel)

```bash
# macOS / Windows (après pip install pylinkit)
pylinkit --scan
pylinkit --device xx:xx:xx:xx:xx:xx --parmr params.txt
```

Dans `params.txt`, vérifier :

```
FW_APP_VERSION = v3.4.x-...
HW_VERSION     = LinkIt V3
```

---

## 9) Dépannage

### `FileNotFoundError: ... manifest.json`

Le fichier pointé n’est pas un paquet DFU. Utilisez l’asset `LinkIt_*_board_dfu-<version>.zip`, pas l’archive source du dépôt.

### `nrfutil` : commande `dfu usb-serial` inconnue

Version **7+** installée (CLI différente). Réinstallez la branche legacy :

**Windows :**

```powershell
py -3 -m pip uninstall -y nrfutil
py -3 -m pip install "nrfutil<7"
```

**macOS :**

```bash
python3 -m pip uninstall -y nrfutil
python3 -m pip install "nrfutil<7"
```

### Port série introuvable

- Refaire la séquence RESET + DBG/GND (§5).
- **Windows** : vérifier l’installation des nRF Command Line Tools ; aucun périphérique avec point d’exclamation dans le Gestionnaire de périphériques.
- **macOS** : `ls /dev/tty.usbmodem*` avec la carte en DFU ; essayer un autre port USB.
- Fermer tout logiciel qui monopolise le port (moniteur série, PuTTY, etc.).

### LED rouge clignotante après le flash

Souvent un problème de compatibilité des paramètres / logs en flash QSPI. Factory reset :

1. Passer en Configuration State (aimant sur le reed switch ~3 s → LED BLEU).
2. `pylinkit --device xx:xx:xx:xx:xx:xx --factw`

### Échec du transfert à mi-parcours

- Câble USB de mauvaise qualité ou trop long.
- Hub USB non alimenté : brancher directement sur le PC.
- Relancer le flash depuis le mode DFU (§5).

---

## 10) Avertissements importants

| À faire | À ne pas faire |
|---|---|
| Flasher avec le paquet `*_dfu*.zip` fourni | Décompresser le ZIP et flasher un `.bin` seul |
| Conserver la calibration usine | Lancer `nrfjprog --eraseall` sans nécessité absolue |
| Utiliser le ZIP correspondant au **bon modèle** (CORE / UW / SB) | Mélanger un firmware UW sur une carte CORE |

En cas de carte endommagée ou vierge nécessitant un reprogrammation complète (bootloader + softdevice), la procédure J-Link décrite dans [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md) (annexe) s’applique — elle **efface la calibration Argos**.

---

## Références

- Guide utilisateur Linkit (wiki) : [User guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/3-%E2%80%90-User-guide)
- Procédure développeur (compilation + flash avancé) : [`FLASH-PROCEDURE.md`](./FLASH-PROCEDURE.md)
- [nRF Command Line Tools](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download) (Windows)
- [PyLinkit](https://github.com/arribada/CLS-Argos-Linkit-pylinkit)
- Forum : [Linkit Core](https://forum.arribada.org/c/linkit-core/8)
