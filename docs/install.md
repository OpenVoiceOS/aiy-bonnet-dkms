# Install

## Requirements

- A Raspberry Pi with the AIY Vision Bonnet, on Raspberry Pi OS with a 6.12 kernel.
- The headers of the running kernel (`linux-headers-$(uname -r)`).
- The packages `dkms` and `device-tree-compiler`. `install.sh` installs them when they are missing.

## Steps

1. Copy the repository to the Pi.
2. Run the installer as root from the repository root:

   ```bash
   sudo ./install.sh
   ```

3. Reboot.

The installer does these steps. You can run it again; each step replaces the earlier result.

1. Removes an earlier DKMS registration of `aiy-bonnet`, copies `driver/` to `/usr/src/aiy-bonnet-<version>`, and runs `dkms install`. DKMS builds the modules again for each kernel that apt installs.
2. Removes modules that were built by hand in `/lib/modules/$(uname -r)/extra/aiy`.
3. Compiles the overlays to `/boot/firmware/overlays/` and adds one `dtoverlay=` line for each to `/boot/firmware/config.txt`, if the line is not there.
4. Installs the udev rule `90-aiy.rules` and the unit template `aiy-stage@.service`, and adds one instance to each boot target ([Boot and shutdown](boot.md)). It removes the units, the helper and the modprobe file of earlier versions.
5. Looks for the firmware files and prints a warning for each missing file.

## Overlays

| Overlay | Devices |
| :--- | :--- |
| `aiy-visionbonnet` | The vision processor on SPI0, the bonnet MCU and the KTD2026 on I2C |
| `aiy-io-vision` | The bonnet MCU |
| `aiy-leds-vision` | The KTD2026 |
| `aiy-patterns` | The `aiy-patterns` device, and the button on GPIO23 as `gpio-keys` |
| `aiy-buzzer` | `pwm-gpio` on GPIO22 and `pwm-beeper` |

## Load order

`aiy_vision` declares `softdep pre: gpio-aiy-io`. The vision driver needs a GPIO of the bonnet MCU. Without the softdep, its first probe can fail with error -517 (probe deferral) and write a message to the kernel log.

`aiy_patterns` declares `softdep pre: leds-ktd202x`. If the LEDs are not registered at probe, the probe defers and runs again later.

## Firmware

The drivers load three Google binary files from `/lib/firmware`. They are not in this repository.

| File | Used by |
| :--- | :--- |
| `myriad_fw.mvcmd` | `aiy-vision`, at probe |
| `aiy_mcu_fw_vision_pvt_0.5.bin` | `aiy-io-i2c`, to update the bonnet MCU |
| `aiy_mcu_fw_vision_pvt2_0.5.bin` | `aiy-io-i2c`, to update the bonnet MCU |

Google published them in the Debian packages `aiy-vision-firmware` and `aiy-io-mcu-firmware` of the AIY apt repository (`https://packages.cloud.google.com/apt`, suite `aiyprojects-stable`). That repository is not available. Get the files from an AIY Projects Raspbian image (`/lib/firmware`, and `/opt/aiy/io-mcu-firmware/`), or from a copy of the packages. Then give their directory to the installer:

```bash
sudo FW_DIR=/path/to/firmware ./install.sh
```

## Check

```bash
dkms status aiy-bonnet
lsmod | grep -E 'aiy|ktd|pwm_gpio|pwm_beeper|gpio_keys'
evtest   # select "aiy-button", press the button: KEY_VOICECOMMAND
ls /sys/bus/platform/drivers/aiy-patterns/
dmesg | grep -E 'aiy|ktd'
```

## Remove

```bash
sudo ./uninstall.sh
sudo reboot
```

The firmware files stay in `/lib/firmware`.
