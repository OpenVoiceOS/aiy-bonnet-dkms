# Boot and shutdown

During boot the button LED is a progress light. The driver renders each stage. Userspace only writes the name of the stage to the file `/sys/devices/platform/aiy-patterns/stage`.

| Stage | Written by | LED |
| :--- | :--- | :--- |
| (probe) | The driver | `pulse` in dark blue (`boot_color`) |
| `local-fs` | `aiy-stage@local-fs.service` | `progress` 20 %, blue |
| `sysinit` | `aiy-stage@sysinit.service` | `progress` 40 %, blue |
| `basic` | `aiy-stage@basic.service` | `progress` 55 %, blue |
| `network-online` | `aiy-stage@network-online.service` | `progress` 75 %, cyan |
| `multi-user` | `aiy-stage@multi-user.service` | `progress` 90 %, cyan |
| `ready` | A program, for example OVOS | `progress` 100 %, green |
| `shutdown` | Each stage unit when it stops | `wipe` in amber, 2 s |

A boot stage changes the LED only while the LED shows `pulse`, `breathe` or `progress`. Thus a stage that finishes late does not hide a pattern that a program set. The stage `shutdown` always changes the LED.

At the last step of reboot and power-off, the driver turns the LED and the buzzer off (platform `shutdown` callback).

The module option `boot_animation=0` stops the pulse at probe. The option `boot_color=0xRRGGBB` sets its colour.

The stages play no sound.

## Check

```bash
systemctl list-units --all --plain --no-legend 'aiy-stage@*'
cat /sys/devices/platform/aiy-patterns/pattern
```
