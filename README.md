# CLS-Argos-Linkit-CORE — variante LoRa (Fondation Octopus)

> **Ce dépôt est un fork de [arribada/CLS-Argos-Linkit-CORE](https://github.com/arribada/CLS-Argos-Linkit-CORE)** (base : `v3.4.6`), maintenu par la [Fondation Octopus](https://github.com/Fondation-Octopus).
>
> Il ajoute au firmware Linkit Core une liaison **I2C vers une carte Adafruit Feather M0 RFM96 (LoRa 433 MHz)** : à chaque fix GPS, la position est transmise à la Feather, qui la diffuse en LoRa vers un récepteur portable. Usage visé : retrouver une balise (tortue marine) après détachement.
>
> - Documentation de la variante : [LORA-SYNC.md](LORA-SYNC.md)
> - Sketches Arduino de la Feather émettrice, du récepteur et des tests : [linkit-lora/](linkit-lora/)
> - Flashage : [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md), [FLASH-DFU-UTILISATEUR.md](FLASH-DFU-UTILISATEUR.md)
>
> *This is a fork of the Arribada/CLS Linkit CORE firmware adding an I2C link to a Feather M0 LoRa board that broadcasts the tracker's GPS position over LoRa. Detailed documentation is in French in [LORA-SYNC.md](LORA-SYNC.md).*
>
> Le firmware d'origine reste la propriété de ses auteurs (CLS / Arribada) ; le dépôt amont ne précise pas encore de licence.

---

Welcome to the CLS-Argos-Linkit-CORE repository! This repository serves as the firmware repository for the Linkit Core device. It is compatible with the GenTracker phone app and works seamlessly with the Pylinkit python tool. Here, you'll find all the necessary firmware files for the Linkit Core device, enabling you to customize and optimize your tracking solutions.

Linkit represents the evolution and consolidation of the Horizon board and the satellite daughter board, which is based on the Artic R2 chipset. It functions as a tracker or beacon utilizing Argos satellite communication. This firmware is also compatible for the Horizon board.

**Wiki Navigation**

* [Home](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/1-%E2%80%90-Home)
* [Overview](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/2-%E2%80%90-Overview)
* [User Guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/3-%E2%80%90-User-guide)
* [Programmer Guide](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki/4-%E2%80%90-Programmer-guide)

For detailed instructions and documentation, please refer to the [wiki](https://github.com/arribada/CLS-Argos-Linkit-CORE/wiki).

Feel free to ask questions on the [Linkit Forum.](https://forum.arribada.org/c/linkit-core/8)

# Hardware compatibility

* Horizon Board
* Linkit CORE
* Linkit Underwater
* Linkit Surfacebox

# Latest Version

* [Linkit Core](https://github.com/arribada/CLS-Argos-Linkit-Hardware): V3.2d
* [Linkit Core Firmware](https://github.com/arribada/CLS-Argos-Linkit-CORE) : [V3.4.3](https://github.com/arribada/CLS-Argos-Linkit-CORE/releases/tag/v3.4.3)
* [PyLinkit](https://github.com/arribada/CLS-Argos-Linkit-pylinkit) : [V3.4.0](https://github.com/arribada/CLS-Argos-Linkit-pylinkit/releases/tag/v3.4.0)
* GenTracker : Last updated on 29/01/2024


# License

# How to Contribute

Thank you so much for offering to help out. We truly appreciate it.

If you'd like to contribute, start by searching through the issues and pull requests to see whether someone else has raised a similar idea or question.

If you decide to add a feature to this library, please create a PR following these best practices:

* Change as little as possible. Do not sumbit a PR that changes 100 lines of whitespace. Break up into multiple PRs if necessary.
* If you've added a new feature document it with a simple example sketch. This serves both as a test of your PR and as a quick way for users to quickly learn how to use your new feature.
* If you add new functions also add them to keywords.txt so that they are properly highlighted in Arduino. Read more.
* Please submit your PR using the release_candidate branch. That way, we can merge and test your PR quickly without changing the master branch


# Owners

<p align="center">
  <img src="https://www.cls-telemetry.com/wp-content/uploads/2021/06/logo-cls.png" alt="Image Description" width="50%">
</p>
<p align="center">
Collaboration with
</p>
<p align="center">
  <img src="https://arribada.org/wp-content/uploads/2022/01/arribada_web_logo_g.svg" alt="Image Description" width="50%">
</p>
