# Boot and shutdown
<!-- agent-hint
covers: the boot stages on the button LED, the units that write them, and the shutdown pattern
source: driver/aiy-patterns.c:stages, systemd/, install.sh
generated: no
verify: python3 docs/check_examples.py
see: patterns.md
-->

The button LED is a progress light during boot. The driver draws each stage, and userspace only writes the name of the stage to a file.

## Stages

The file is `/sys/devices/platform/aiy-patterns/stage`, and only root can write it.

| Stage | Written by | Pattern | `pattern_color` | `pattern_value` | `pattern_period_ms` |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `local-fs` | `aiy-stage@local-fs.service` | `progress` | `0040ff` | 20 | 1500 |
| `sysinit` | `aiy-stage@sysinit.service` | `progress` | `0040ff` | 40 | 1500 |
| `basic` | `aiy-stage@basic.service` | `progress` | `0040ff` | 55 | 1500 |
| `network-online` | `aiy-stage@network-online.service` | `progress` | `00c0c0` | 75 | 1500 |
| `multi-user` | `aiy-stage@multi-user.service` | `progress` | `00c0c0` | 90 | 1500 |
| `ready` | `aiy-stage-ready.service`, after `multi-user.target` | `progress` | `00c000` | 100 | 1500 |
| `shutdown` | Each `aiy-stage@` unit when it stops | `wipe` | `ffa000` | 0 | 2000 |

The boot stages use `000008` as `pattern_color2`, and `shutdown` uses `000000`. Before the first stage, the driver shows `pulse` in the colour `boot_color`.

A read of `stage` returns the last stage that the driver processed, or `none`.

## Rules

- The driver shows the boot stages in order and holds each one for at least 1.5 s.
- Stages only move forward. The driver ignores a stage that is not after the stage that it processed last.
- A boot stage changes the LED only while `pattern` is `pulse`, `breathe` or `progress`. Thus a late stage does not hide another pattern that a program set.
- The stage `shutdown` always changes the LED, and it drops the stages that wait.
- With `boot_animation=0`, the LED is off after probe, so the boot stages do not show.
- At reboot and power-off, the driver turns the LEDs and the buzzer off.

A stage unit does not run when the file `stage` does not exist at the start of the unit (`ConditionPathExists`). Thus, when the driver loads late, the LED starts at a later stage.

## Ready

When the driver processes `ready`, the buzzer plays one `chirp` (160 ms). It chirps once for each load of the driver. About 60 s later, the driver sets `pattern` to `off`, when `pattern` is still `progress`.

## Integration

A drop-in, for example `/etc/systemd/system/aiy-stage-ready.service.d/ovos.conf`, can delay `ready` until an application is ready. Without a drop-in, `ready` follows `multi-user.target`.

## Check

```bash
systemctl list-units --all --plain --no-legend 'aiy-stage*'
cat /sys/devices/platform/aiy-patterns/stage
cat /sys/devices/platform/aiy-patterns/pattern
```

---
[← Pins](pins.md) · [Home](index.md)
