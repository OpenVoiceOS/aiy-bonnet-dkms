# aiy-bonnet-dkms

Linux 6.12 drivers for the Google AIY Vision Bonnet on a Raspberry Pi, packaged for DKMS, plus a kernel pattern engine for the button LED and the buzzer.

```bash
sudo ./install.sh
sudo reboot
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)
echo 00c0c0 > $D/pattern_color
echo breathe > $D/pattern
echo ok > $D/sound
```

The pattern files and pattern names are the same as in `leds-sj201`, so the same OVOS code drives a Mark II ring and an AIY button.

## Modules

| Module | Function |
| :--- | :--- |
| `aiy-io-i2c` | The bonnet MCU on I2C address 0x51, and its firmware update |
| `gpio-aiy-io` | The GPIO pins of the bonnet MCU |
| `pwm-aiy-io` | The PWM channels of the bonnet MCU |
| `aiy-adc` | The ADC channels of the bonnet MCU (IIO) |
| `leds-ktd202x` | The KTD2026 LED driver: button RGB LED and privacy LED |
| `aiy-vision` | The Myriad 2 vision processor on SPI |
| `aiy-patterns` | Light patterns on the button LED, tone patterns on the buzzer |

## Documentation

See [docs/index.md](docs/index.md).

## Credits and license

The drivers `aiy-io-i2c`, `gpio-aiy-io`, `pwm-aiy-io`, `aiy-adc`, `leds-ktd202x`, `aiy-vision` and the bonnet overlays come from the Google AIY Projects driver tree for Raspberry Pi (`drivers-raspi`), Copyright 2017 Google. This repository ports them to Linux 6.12.

All code is GPL-2.0. The firmware files are Google binaries and are not part of this repository ([Install](docs/install.md#firmware)).
