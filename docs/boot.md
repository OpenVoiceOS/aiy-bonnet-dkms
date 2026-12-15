# Boot and shutdown

During boot the button LED is a progress light. The driver renders each stage. Userspace only writes the name of the stage to the file `/sys/devices/platform/aiy-patterns/stage`. A read of the file returns the last stage that the driver processed, or `none`. The driver ignores a stage that is not after the current stage. While a user pattern runs, it processes a stage without showing it.

| Stage | Written by | LED |
| :--- | :--- | :--- |
| (probe) | The driver | `pulse` in dark blue (`boot_color`) |
| `local-fs` | `aiy-stage@local-fs.service` | `progress` 20 %, blue |
| `sysinit` | `aiy-stage@sysinit.service` | `progress` 40 %, blue |
| `basic` | `aiy-stage@basic.service` | `progress` 55 %, blue |
| `network-online` | `aiy-stage@network-online.service` | `progress` 75 %, cyan |
| `multi-user` | `aiy-stage@multi-user.service` | `progress` 90 %, cyan |
| `ready` | `aiy-stage-ready.service`, after `multi-user.target` | `progress` 100 %, green, and one chirp |
| `shutdown` | Each stage unit when it stops | `wipe` in amber, 2 s |

When the driver loads after a target, the stage unit of that target does not run, because the file `stage` does not exist yet (`ConditionPathExists`). The LED then starts at a later stage.

A boot stage changes the LED only while the LED shows `pulse`, `breathe` or `progress`. Thus a stage that finishes late does not hide a pattern that a program set. The stage `shutdown` always changes the LED.

At the last step of reboot and power-off, the driver turns the LED and the buzzer off (platform `shutdown` callback).

The module option `boot_animation=0` stops the pulse at probe. The option `boot_color=0xRRGGBB` sets its colour.

The boot is complete when `multi-user.target` is reached. Then `aiy-stage-ready.service` writes `ready`, and the buzzer plays one short `chirp` (160 ms). It plays once for each boot. The driver turns the LED off 60 s after `ready`.

The driver shows the stages in order and holds each stage for at least 1.5 s, so a fast boot still shows each stage. Stages only move forward: the driver ignores a stage that is not after the stage on the LED.

## Integration

A drop-in, for example `/etc/systemd/system/aiy-stage-ready.service.d/ovos.conf`, may delay `ready` until an application is ready. Without a drop-in, the OS signal applies.

## Check

```bash
systemctl list-units --all --plain --no-legend 'aiy-stage*'
cat /sys/devices/platform/aiy-patterns/pattern
```
