# CLS-Argos-Linkit-CORE — LoRa variant (Fondation Octopus)

> **This repository is a fork of [arribada/CLS-Argos-Linkit-CORE](https://github.com/arribada/CLS-Argos-Linkit-CORE)** (base: `v3.4.6`), maintained by the [Fondation Octopus](https://github.com/Fondation-Octopus).
>
> It adds to the Linkit Core firmware an **I2C link to an Adafruit Feather M0 RFM96 board (LoRa 433 MHz)**: on each GPS fix, the position is sent to the Feather, which broadcasts it over LoRa to a handheld receiver. Intended use: finding a tag (sea turtle) after it has been released.
>
> - Documentation of the variant: [LORA-SYNC.md](LORA-SYNC.md)
> - Arduino sketches for the transmitter Feather, the receiver and the tests: [linkit-lora/](linkit-lora/)
> - Flashing: [FLASH-PROCEDURE.md](FLASH-PROCEDURE.md) (build + flash), [FLASH-DFU-USER.md](FLASH-DFU-USER.md) (flash a prebuilt firmware)
>
> The original firmware remains the property of its authors (CLS / Arribada); the upstream repository does not specify a licence yet.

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
