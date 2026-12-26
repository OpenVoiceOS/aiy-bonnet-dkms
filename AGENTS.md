# aiy-bonnet-dkms

Linux 6.12 DKMS drivers for the Google AIY Vision Bonnet, with light and tone patterns (`aiy-patterns`). It has no Python package.

## Map

| Path | Contents |
| :--- | :--- |
| `driver/aiy-patterns.c` | Patterns, sounds, boot stages, speech, MIDI synth, and the sysfs files of the `aiy-patterns` device |
| `driver/aiy-io-i2c.c`, `gpio-aiy-io.c`, `pwm-aiy-io.c`, `aiy-adc.c` | The bonnet MCU and its GPIO, PWM and ADC devices. `aiy-io-i2c.c` has the MCU sysfs files, such as `update_firmware` |
| `driver/leds-ktd202x.c` | The KTD2026 LED driver and its sysfs register files |
| `driver/aiy-vision.c` | The vision processor (`Movidius Myriad 2`) |
| `driver/Kbuild`, `Makefile`, `dkms.conf` | Build and DKMS registration |
| `driver/90-aiy.rules` | udev rule: the group `gpio` gets write access |
| `overlays/` | Device tree overlays |
| `systemd/` | Boot stage units |
| `install.sh`, `uninstall.sh` | Install and removal on the Pi, as root |
| `docs/` | User documentation and `check_examples.py` |

## Checks

The workflow `.github/workflows/build.yml` runs on each pull request to `dev`, on an arm64 runner with Debian trixie headers:

```bash
make -C "$KDIR" M=$PWD/driver W=1 modules
for f in overlays/*-overlay.dts; do dtc -@ -q -I dts -O dtb -o /dev/null "$f"; done
for f in $(git ls-files '*.sh'); do sh -n "$f"; done
```

`KDIR` is the directory of the kernel headers. No workflow runs the docs check, so run it after a change to the code or the docs:

```bash
python3 docs/check_examples.py
```

## Rules

- A compiler warning in a `.c` or `.h` file fails the build workflow.
- Each overlay must compile with `dtc`, and each shell script must pass `sh -n`.
- A module needs a line in `Kbuild` and a `BUILT_MODULE_NAME` entry in `dkms.conf`.
- `install.sh` copies only `*.c`, `*.h`, `Kbuild` and `dkms.conf` from `driver/`.
- A writable sysfs file needs an entry in `90-aiy.rules`, or only root can write it.
- The `conventional-label` workflow labels a pull request from its title.
