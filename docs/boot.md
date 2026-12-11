# Boot and shutdown

With `boot_animation=1` (set in `/etc/modprobe.d/aiy-bonnet.conf`), the driver pulses the button LED in `boot_color` from probe.

| Unit | When | Pattern |
| :--- | :--- | :--- |
| `aiy-leds-boot.service` | Before `sysinit.target` | `breathe` in blue, 3 s |
| `aiy-leds-stage@local-fs.service` | After `local-fs.target` | `progress` 20 % |
| `aiy-leds-stage@sysinit.service` | After `sysinit.target` | `progress` 40 % |
| `aiy-leds-stage@basic.service` | After `basic.target` | `progress` 55 % |
| `aiy-leds-stage@network-online.service` | After `network-online.target` | `progress` 75 %, cyan |
| `aiy-leds-stage@multi-user.service` | After `multi-user.target` | `progress` 90 %, cyan |
| `aiy-leds-ready.service` | After `multi-user.target` | sound `chirp` |
| `aiy-leds-shutdown.service` | Before shutdown, reboot, halt and power-off | `wipe` in amber, 2 s |

A stage unit changes the LED only when the pattern is `pulse`, `breathe` or `progress`. When another program set a pattern earlier, the stage unit leaves the LED alone.

At reboot and power-off, the driver turns the LED and the buzzer off (platform `shutdown` callback).

## Helper

```text
aiy-leds-pattern PATTERN [RRGGBB [PERIOD_MS [VALUE [RRGGBB2]]]]
aiy-leds-pattern stage TARGET
aiy-leds-pattern sound SOUND [PERIOD_MS]
```

The helper waits up to 10 s for the driver, then writes the files.
