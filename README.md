# aiy-bonnet-dkms
<!-- agent-hint
covers: what the package installs, how to install it, and where each topic is documented
source: install.sh, driver/dkms.conf, driver/aiy-patterns.c, driver/90-aiy.rules
generated: no
verify: python3 docs/check_examples.py
see: docs/index.md
-->

This package holds Linux 6.12 drivers for the Google AIY Vision Bonnet on a Raspberry Pi. DKMS builds the modules. A kernel pattern engine drives the button LED and the buzzer. The drivers do all the hardware setup. Userspace gets systemd units for the boot stages and a udev rule for file access.

## Install

You need Raspberry Pi OS with a 6.12 kernel and the headers of that kernel. Install from a clone of this repository:

```bash
git clone https://github.com/OpenVoiceOS/aiy-bonnet-dkms
cd aiy-bonnet-dkms
sudo ./install.sh
sudo reboot
```

The vision processor needs a Google firmware file that is not in this repository. The button LED and the buzzer work without it. See [Firmware](docs/install.md#firmware).

## Quickstart

A user in the group `gpio` runs these commands:

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)
echo 00c0c0 > $D/pattern_color
echo breathe > $D/pattern
echo ok > $D/sound
```

The button LED breathes in cyan, and the buzzer plays two short notes.

The pattern names and the pattern files are the same as in the `leds-sj201` driver of [mycroft-sj201-dkms](https://github.com/OpenVoiceOS/mycroft-sj201-dkms). Thus a program that writes these files can drive both boards. The file `frame` differs, because the SJ201 has 12 LEDs.

## Modules

| Module | Function |
| :--- | :--- |
| `aiy-io-i2c` | The bonnet MCU on I2C address 0x51, and its firmware update |
| `gpio-aiy-io` | The GPIO pins of the bonnet MCU |
| `pwm-aiy-io` | The PWM channels of the bonnet MCU |
| `aiy-adc` | The ADC channels of the bonnet MCU (IIO) |
| `leds-ktd202x` | The KTD2026 LED driver: button RGB LED and privacy LED |
| `aiy-vision` | The Movidius Myriad 2 vision processor (Intel) on SPI |
| `aiy-patterns` | Light patterns on the button LED, tone patterns on the buzzer, an optional MIDI port |

## Documentation

| Page | What you get there |
| :--- | :--- |
| [Install](docs/install.md) | The installer steps, the overlays, the firmware, the check and the removal |
| [Patterns](docs/patterns.md) | The sysfs files and each light pattern |
| [Buzzer](docs/buzzer.md) | The sound patterns, the volume and the MIDI synth |
| [Speech](docs/say.md) | Droid-like chatter from a text |
| [Pins](docs/pins.md) | The Raspberry Pi pins and the bonnet devices |
| [Boot and shutdown](docs/boot.md) | The button LED as a boot progress light |
| [OpenVoiceOS technical manual](https://openvoiceos.github.io/beta-technical-manual/ecosystem-index/) | The entry for this repository in the ecosystem index |

## Credits and license

The drivers `aiy-io-i2c`, `gpio-aiy-io`, `pwm-aiy-io`, `aiy-adc`, `leds-ktd202x`, `aiy-vision` and the bonnet overlays come from the Google AIY Projects driver tree for Raspberry Pi (`drivers-raspi`), Copyright 2017 Google. This repository ports them to Linux 6.12.

Licences:

- The Google drivers and the bonnet overlays: GPL-2.0, as Google released them.
- `aiy-patterns` and the `aiy-buzzer` and `aiy-patterns` overlays: MIT or GPL-2.0 (`Dual MIT/GPL`), at your choice.
- The systemd units, the udev rule and the install scripts: MIT.

The licence texts are in [LICENSES](LICENSES). The firmware files are Google binaries and are not part of this repository.
