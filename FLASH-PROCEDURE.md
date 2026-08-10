# Procédure de flash du firmware Linkit Core (Windows 11)

Cette procédure décrit, de A à Z, comment compiler le firmware de la carte
**Linkit Core rev 3.2** et le flasher depuis un PC sous **Windows 11 Pro**, en
utilisant **Docker Desktop** pour la compilation et **`nrfutil`** pour le flash
USB DFU.

Elle préserve la calibration Argos faite en usine (contrairement à un flash
J-Link complet via `nrfjprog --eraseall`).

---

## Sommaire

1. [Pré-requis](#1-pré-requis)
2. [Préparer l'environnement Windows](#2-préparer-lenvironnement-windows)
3. [Construire l'image Docker de compilation](#3-construire-limage-docker-de-compilation)
4. [Compiler le firmware](#4-compiler-le-firmware)
5. [Passer la carte en mode DFU](#5-passer-la-carte-en-mode-dfu)
6. [Flasher la carte](#6-flasher-la-carte)
7. [Vérifier que le firmware a démarré](#7-vérifier-que-le-firmware-a-démarré)
8. [Dépannage](#8-dépannage)
9. [Annexe : autres méthodes de flash](#9-annexe--autres-méthodes-de-flash)

---

## 1) Pré-requis

| Matériel / logiciel | Détail |
|---|---|
| Carte Linkit Core | rev 3.2 (modèle `CORE`) |
| Câble micro-USB | bonne qualité, **pas un simple câble de charge** |
| PC | Windows 11 Pro |
| Docker Desktop | en mode Linux containers, WSL2 activé |
| Python 3.10+ | pour `nrfutil` |
| nRF Command Line Tools | Windows, pour les pilotes Segger J-Link et le port COM Nordic |
| `nrfutil` (Python, v5.x ou v6.x **legacy**) | **PAS** la nouvelle v7+ qui a une CLI différente |

> ⚠️ **Ne jamais** lancer `nrfjprog -f nrf52 --eraseall` sur une carte calibrée
> en usine sans nécessité absolue : cela efface la calibration Argos, qu'il
> faudra refaire entièrement (banc VNA / spectrogramme + script CLS).

---

## 2) Préparer l'environnement Windows

### 2.1 Installer Python et `nrfutil`

```powershell
winget install -e --id Python.Python.3.11
py -3 -m pip install --upgrade pip
py -3 -m pip install "nrfutil<7"
```

Vérification :

```powershell
nrfutil version
```

Doit afficher une version de la branche `5.x` ou `6.x`.

### 2.2 Installer les nRF Command Line Tools (pour les pilotes USB Nordic)

Téléchargez et installez la dernière version pour Windows depuis
[nordicsemi.com](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download).

Ces outils installent aussi les pilotes Segger J-Link, indispensables pour que
le port COM Nordic apparaisse correctement quand la carte passe en DFU.

### 2.3 Vérifier que Docker tourne

```powershell
docker --version
docker info --format "{{.OSType}} / {{.OperatingSystem}}"
```

Doit afficher `linux / Docker Desktop`.

---

## 3) Construire l'image Docker de compilation

Le `Dockerfile` à la racine du dépôt prépare la chaîne de compilation :
`gcc-arm-none-eabi 10-2020-q4`, `cmake/ninja`, `mergehex` (via nRF Command Line
Tools 10.24.2), `nrfutil 6.1.7` legacy.

À la racine du dépôt, dans PowerShell :

```powershell
docker build -t linkit-builder .
```

Compter 5-10 min la première fois (téléchargement du compilateur ARM ~600 Mo et
des nRF tools ~150 Mo). Les fois suivantes, Docker utilise son cache et
l'opération est immédiate.

Vérification rapide de l'image :

```powershell
docker run --rm linkit-builder bash -lc "mergehex --version; nrfutil version; arm-none-eabi-gcc --version | head -1"
```

Attendu :

```
mergehex 10.24.2
nrfutil version 6.1.7
arm-none-eabi-gcc (GNU Arm Embedded Toolchain 10-2020-q4-major) 10.2.1
```

---

## 4) Compiler le firmware

### 4.1 Lancer un conteneur interactif

Depuis la racine du dépôt :

```powershell
docker run --rm -it -v "${PWD}:/usr/src/app" -w /usr/src/app linkit-builder bash
```

Tout ce qui suit se passe **dans le shell du conteneur**.

### 4.2 Compiler le bootloader sécurisé

```bash
cd ports/nrf52840/bootloader/gentracker_secure_bootloader/gentracker_v1.0/armgcc
make mergehex
cd /usr/src/app
```

### 4.3 Compiler l'application

```bash
mkdir -p ports/nrf52840/build/CORE
cd ports/nrf52840/build/CORE

# Tag de version - apparaîtra dans FW_APP_VERSION dans les paramètres lus par pylinkit
echo "v3.4.6-local" > TAG_NAME

cmake -DCMAKE_TOOLCHAIN_FILE=../../toolchain_arm_gcc_nrf52.cmake \
      -DDEBUG_LEVEL=4 \
      -DBOARD=LINKIT \
      -DCMAKE_BUILD_TYPE=Release \
      -DMODEL=CORE \
      ../..

make -j 4
```

Les options de `cmake` choisissent la variante de la carte :

| Option | Linkit Core (rev 3.x) | Linkit Underwater | Linkit Surfacebox | Horizon V4 |
|---|---|---|---|---|
| `BOARD` | `LINKIT` | `LINKIT` | `LINKIT` | `HORIZON` |
| `MODEL` | `CORE` | `UW` | `SB` | `CORE` |

### 4.4 (Optionnel) Générer le hex complet pour J-Link

Utile si vous voulez aussi pouvoir reflasher via sonde Segger J-Link :

```bash
nrfutil settings generate \
  --family NRF52840 \
  --application LinkIt_CORE_board.hex \
  --application-version 0 \
  --bootloader-version 1 \
  --bl-settings-version 2 \
  --app-boot-validation VALIDATE_ECDSA_P256_SHA256 \
  --sd-boot-validation VALIDATE_ECDSA_P256_SHA256 \
  --softdevice ../../drivers/nRF5_SDK_17.0.2/components/softdevice/s140/hex/s140_nrf52_7.2.0_softdevice.hex \
  --key-file ../../nrfutil_pkg_key.pem \
  settings.hex

mergehex -m ../../bootloader/gentracker_secure_bootloader/gentracker_v1.0/armgcc/_build/cls_bootloader_v1_linkit_merged.hex LinkIt_CORE_board.hex -o m1.hex
mergehex -m m1.hex settings.hex -o LinkIt_CORE_board_merged.hex
rm -f m1.hex settings.hex
```

### 4.5 Sortir du conteneur

```bash
exit
```

Les artéfacts sont accessibles côté Windows dans :

```
ports\nrf52840\build\CORE\
├── LinkIt_CORE_board.hex          (hex application seule)
├── LinkIt_CORE_board.elf          (debug, utile avec gdb / addr2line)
├── LinkIt_CORE_board.img          (image firmware OTA via BLE - pylinkit)
├── LinkIt_CORE_board_dfu.zip      (paquet DFU USB - ce qu'on flashe)
└── LinkIt_CORE_board_merged.hex   (hex tout-en-un, J-Link)
```

Le fichier qui nous intéresse pour le flash USB est `LinkIt_CORE_board_dfu.zip`
(typiquement ~500-600 Ko).

### 4.6 Vérification rapide du paquet DFU

```powershell
Add-Type -AssemblyName System.IO.Compression.FileSystem
$z = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path .\ports\nrf52840\build\CORE\LinkIt_CORE_board_dfu.zip))
$z.Entries | Select-Object FullName, Length
$z.Dispose()
```

Doit lister `manifest.json` + un `*.bin` + un `*.dat`. Si `manifest.json` est
absent, ce n'est pas un paquet DFU (probablement une archive de code source).

---

## 5) Passer la carte en mode DFU

1. Alimenter la carte (USB ou batterie 4.2 V branchée sur J1).
2. **Maintenir SW1 (RESET)** enfoncé.
3. En même temps, **court-circuiter DBG ↔ GND** sur le connecteur J4 (un
   simple fil ou une pince crocodile suffit).
4. **Relâcher SW1**.
5. La LED STATUS doit devenir **VERT FIXE** : la carte est en bootloader DFU.
6. Dans le **Gestionnaire de périphériques** Windows → **Ports (COM et LPT)**,
   un nouveau périphérique apparaît :

   ```
   nRF52 SDFU USB (COMx)
   ```

   ou, selon le pilote installé :

   ```
   Nordic Semiconductor ASA (VID 1915 PID 521F)
   ```

   Noter le numéro `COMx`.

---

## 6) Flasher la carte

Depuis PowerShell, à la racine du dépôt, en remplaçant `COMx` par le port
relevé à l'étape précédente :

```powershell
nrfutil dfu usb-serial -p COMx -pkg .\ports\nrf52840\build\CORE\LinkIt_CORE_board_dfu.zip
```

Le transfert dure 10-20 s ; une barre de progression atteint 100 %, puis la
carte **redémarre automatiquement** sur la nouvelle application.

> ⚠️ Important : ne **jamais** décompresser le zip. `nrfutil` le décompresse
> lui-même dans `%TEMP%\nrf_dfu_*` ; lui passer un dossier ou un fichier `.bin`
> nu ne marchera pas.

---

## 7) Vérifier que le firmware a démarré

### Par les LEDs

| Étape | LED STATUS |
|---|---|
| u-boot + flash | BLANC fixe |
| Boot applicatif | BLANC clignotant |
| Pre-Operational (5 s) | VERT clignotant (batterie nominale) ou JAUNE (batterie faible) |
| Operational | selon `LED_MODE` |

### Par la trace UART

Sur J4, brancher un FTDI 3.3 V (DBG → RX, GND → GND), config **`460800 8N1`**
sans contrôle de flux. Sous PuTTY (mode *Serial*) on doit voir :

```
[TRACE] Timer...
[TRACE] RGB LED...
...
[INFO]  Firmware Version: v3.4.6-local-...
```

La ligne `Firmware Version` reflète le contenu de `TAG_NAME` défini à
l'étape 4.3 : c'est la confirmation absolue que c'est bien votre build qui
tourne sur la carte.

### Par BLE / pylinkit

```powershell
py -3 -m pip install pylinkit
pylinkit --scan
pylinkit --device xx:xx:xx:xx:xx:xx --parmr params.txt
```

Chercher dans `params.txt` :

```
FW_APP_VERSION = v3.4.6-local-...
HW_VERSION     = LinkIt V3
```

---

## 8) Dépannage

### `FileNotFoundError: ... manifest.json` au moment du flash

Le zip pointé n'est pas un paquet DFU. Cas typique : on a téléchargé l'archive
**Source code** d'une release GitHub (nom de la forme `CLS-Argos-Linkit-CORE-X.Y.Z.zip`)
au lieu de l'asset `LinkIt_CORE_board_dfu-X.Y.Z.zip`. Utilisez l'artéfact
produit par le build (étape 4) ou téléchargez l'**asset** de la release, pas le
**source code**.

### Le build Docker échoue sur `nRF-Command-Line-Tools_10_13_0`

Nordic a déplacé/supprimé cette ancienne URL. Le `Dockerfile` du dépôt a été
mis à jour pour utiliser le `.deb` officiel `10.24.2`. Si vous reprenez un
ancien `Dockerfile`, mettez à jour la couche concernée.

### `nrfutil` invalid command (`dfu usb-serial` inconnue)

Vous avez probablement installé `nrfutil` **v7+** qui est un binaire Rust à la
CLI très différente. Désinstallez et réinstallez la version legacy :

```powershell
py -3 -m pip uninstall -y nrfutil
py -3 -m pip install "nrfutil<7"
```

### Port COM absent en mode DFU

- Re-faire la séquence RESET + DBG/GND, parfois ça nécessite deux tentatives.
- Vérifier que **nRF Command Line Tools** ont bien été installés (les pilotes
  Segger viennent avec) : Gestionnaire de périphériques → vérifier qu'aucun
  périphérique n'a un point d'exclamation.
- Brancher directement sur un port USB du PC, **pas** un hub passif.

### `LED rouge clignotante` après flash

Erreur applicative typique : le format du fichier de paramètres ou des logs
sur la flash QSPI n'est plus compatible avec la nouvelle version du firmware.
Faire un **factory reset** :

1. Mettre la carte en Configuration State (magnet sur le reed switch 3 s →
   LED BLEU).
2. `pylinkit --device xx:xx:xx:xx:xx:xx --factw`.

### Builds qui ne reflètent pas mes modifications de code

Le cache CMake peut tenir des chemins absolus. Si vous changez la machine ou
nettoyez le dépôt, supprimer le dossier `ports/nrf52840/build/CORE` et
relancer la séquence `cmake … && make -j 4` complète.

### Erreur `bad interpreter: No such file or directory` sur un script `.sh`

Fins de lignes CRLF (Windows). Dans le conteneur :

```bash
apt-get install -y dos2unix
find ports/nrf52840 -name "*.sh" -exec dos2unix {} \;
```

---

## 9) Annexe : autres méthodes de flash

### A. Flash complet J-Link (initial / réparation bootloader)

⚠️ **Efface la calibration Argos.** À n'utiliser que sur carte vierge ou
endommagée.

Pré-requis : sonde Segger J-Link + adaptateur Tag-Connect sur J3 + nRF
Command Line Tools installés côté Windows.

```powershell
nrfjprog -f nrf52 --eraseall
nrfjprog -f nrf52 --program .\ports\nrf52840\build\CORE\LinkIt_CORE_board_merged.hex --sectoranduicrerase
nrfjprog -f nrf52 --reset
```

### B. OTA BLE

Pré-requis : carte déjà programmée, BLE actif (Configuration State ou
Operational selon paramétrage), fichier `.img`.

```powershell
pylinkit --device xx:xx:xx:xx:xx:xx --fw .\ports\nrf52840\build\CORE\LinkIt_CORE_board.img
```

Durée ~4-5 min pour une image ~400 Ko. **Reset hardware obligatoire après
transfert** pour activer la nouvelle image (`pylinkit --rstbw`).

### C. Conversion d'une carte Horizon ↔ Linkit

La QSPI peut contenir des résidus incompatibles. Effacement complet via
script `qspi.ini` (J-Link nécessaire) :

```powershell
nrfjprog -f nrf52 --eraseall
nrfjprog --qspiini ports\nrf52840\qspi.ini --qspieraseall
nrfjprog -f nrf52 --program <bootloader>.hex --sectoranduicrerase
nrfjprog -f nrf52 --reset
```

---

## Références

- [Wiki - User guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/3-%E2%80%90-User-guide)
- [Wiki - Programmer guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/4-%E2%80%90-Programmer-guide-%F0%9F%9A%A7)
- [`Dockerfile`](./Dockerfile) — chaîne de compilation reproductible
- [`Jenkinsfile`](./Jenkinsfile) — séquence de build de référence (CI)
- [nRF Command Line Tools (download)](https://www.nordicsemi.com/Products/Development-tools/nRF-Command-Line-Tools/Download)
