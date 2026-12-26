# Install
<!-- agent-hint
covers: how to install, check and remove the drivers, and which firmware files they read
source: install.sh, uninstall.sh, driver/dkms.conf, driver/Makefile, overlays/, driver/aiy-vision.c, driver/aiy-io-i2c.c
generated: no
verify: python3 docs/check_examples.py
see: patterns.md
-->

This page tells you how to install the drivers on a Raspberry Pi, check the result and remove them.

## Requirements

- A Raspberry Pi with the AIY Vision Bonnet, on Raspberry Pi OS with a 6.12 kernel.
- The headers of the running kernel (`linux-headers-$(uname -r)`). `install.sh` does not install them.
- The packages `dkms` and `device-tree-compiler`. `install.sh` installs them when they are missing.

## Steps

1. Copy the repository to the Pi.
2. Run the installer as root from the repository root:

   ```bash
   sudo ./install.sh
   ```

3. Reboot.

## What the installer does

You can run the installer again.

1. It removes the DKMS registration of `aiy-bonnet` with the same version. It copies the sources in `driver/` to `/usr/src/aiy-bonnet-<version>` and runs `dkms install`.
2. It removes the directory `/lib/modules/$(uname -r)/extra/aiy`, which can hold modules that were built by hand.
3. It compiles the overlays and copies them to `/boot/firmware/overlays/`. It adds one `dtoverlay=` line for each overlay to the end of `/boot/firmware/config.txt`, if the line is not there.
4. It installs the udev rule `90-aiy.rules`, the unit template `aiy-stage@.service` and the unit `aiy-stage-ready.service`. It enables that unit and adds one `aiy-stage@` instance to each boot target ([Boot and shutdown](boot.md)).
5. It copies missing firmware files from `FW_DIR`, and prints one warning that lists the files that stay missing.

The installer also removes the units `aiy-leds-*` and the file `/usr/local/sbin/aiy-leds-pattern`, when they exist. It renames `/etc/modprobe.d/aiy-bonnet.conf` to `aiy-bonnet.conf.bak`. Thus put your module options in a file with another name.

DKMS builds the modules again for each kernel that apt installs, when the headers of that kernel are there.

## Overlays

| Overlay | Devices |
| :--- | :--- |
| `aiy-visionbonnet` | The vision processor on SPI0, the bonnet MCU with its GPIO, and the KTD2026 on I2C |
| `aiy-io-vision` | The bonnet MCU |
| `aiy-leds-vision` | The KTD2026 |
| `aiy-patterns` | The `aiy-patterns` device, and the button on GPIO23 as `gpio-keys` |
| `aiy-buzzer` | `pwm-gpio` on GPIO22 and the buzzer node |

## Load order

`aiy_vision` declares `softdep pre: gpio-aiy-io`. The vision driver needs a GPIO of the bonnet MCU for the reset line. Without that GPIO, the probe of the vision driver is deferred.

`aiy_patterns` declares `softdep pre: leds-ktd202x`. If the button LEDs are not registered at probe, the probe is deferred and runs again later.

## Firmware

The drivers read three Google binary files from `/lib/firmware`. They are not in this repository.

| File | Used by |
| :--- | :--- |
| `myriad_fw.mvcmd` | `aiy-vision`, at probe |
| `aiy_mcu_fw_vision_pvt_0.5.bin` | `aiy-io-i2c`, for an update of the bonnet MCU |
| `aiy_mcu_fw_vision_pvt2_0.5.bin` | `aiy-io-i2c`, for an update of the bonnet MCU |

The drivers do not update the bonnet MCU by themselves. An update starts only when root writes a file name to the sysfs file `update_firmware`:

```bash
echo aiy_mcu_fw_vision_pvt_0.5.bin | sudo tee /sys/bus/i2c/devices/*-0051/update_firmware
```

The two file names differ by `pvt` and `pvt2`. Update the MCU only when you know which file your board needs.

Without `myriad_fw.mvcmd`, the probe of `aiy-vision` fails, and `/dev/vision_spicomm` does not exist.

Google published the files in the Debian packages `aiy-vision-firmware` and `aiy-io-mcu-firmware`. Get them from an AIY Projects Raspbian image (`/lib/firmware` and `/opt/aiy/io-mcu-firmware/`), or from a copy of the packages. Then give their directory to the installer:

```bash
sudo FW_DIR=/path/to/firmware ./install.sh
```

## Check

```bash
dkms status aiy-bonnet
lsmod | grep -E 'aiy|ktd|pwm_gpio|gpio_keys'
ls /sys/bus/platform/drivers/aiy-patterns/
ls /dev/vision_spicomm
sudo dmesg | grep -E 'aiy|ktd'
evtest   # select "aiy-button", press the button: KEY_VOICECOMMAND
```

The command `evtest` comes from the package `evtest`, which `install.sh` does not install.

## Remove

```bash
sudo ./uninstall.sh
sudo reboot
```

The script removes the units, the udev rule, the overlays, their `dtoverlay=` lines and the DKMS registration. The firmware files stay in `/lib/firmware`. Your files in `/etc/modprobe.d/` stay too.

---
[Home](index.md) · [Patterns →](patterns.md)
