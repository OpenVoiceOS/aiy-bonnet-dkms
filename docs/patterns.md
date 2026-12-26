# Patterns
<!-- agent-hint
covers: the sysfs files of the driver, the front LED, each light pattern and the module options
source: driver/aiy-patterns.c, driver/90-aiy.rules
generated: no
verify: python3 docs/check_examples.py
see: buzzer.md, boot.md
-->

The `aiy-patterns` driver shows light patterns on the RGB LED of the arcade button. This page gives the files that control them. The kernel runs each animation, so one write starts it and no process has to stay alive.

## Example

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)
echo ff6000 > $D/pattern_color
echo candle > $D/pattern
```

The LED flickers in orange like a candle until the next write to `pattern`.

## Steps

1. Find the device directory: `D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)`.
2. Write the colours, the period, the brightness or the value first.
3. Write the pattern name to `$D/pattern` last.

A write to a colour, the brightness or the value changes a running pattern at once, and the animation keeps its phase. A write to `pattern` with another name, or a write to `pattern_period_ms`, starts the animation again from its beginning.

## Pattern files

| File | Access | Values | Default | Effect |
| :--- | :--- | :--- | :--- | :--- |
| `patterns` | read | names | — | The names of all patterns, separated by spaces |
| `pattern` | read, write | a name | `pulse`, or `off` with `boot_animation=0` | The running pattern |
| `pattern_color` | read, write | `RRGGBB`, also `#RRGGBB` or `0xRRGGBB` | module option `boot_color` | The main colour |
| `pattern_color2` | read, write | `RRGGBB`, also `#RRGGBB` or `0xRRGGBB` | `000000` | The second colour |
| `pattern_period_ms` | read, write | 300 to 20000 | 3000 | The length of one animation cycle |
| `pattern_brightness` | read, write | 0 to 255 | 255 | Scales the output of every pattern |
| `pattern_value` | read, write | 0 to 100 | 0 | The percentage that `level` and `progress` show |
| `frame` | read | `RRGGBB` for the button LED, then `RRGGBB` for the front LED | — | The colours that the driver last sent to the LEDs |

The defaults are the values at driver load. A boot stage that the LED shows also writes `pattern_color`, `pattern_color2`, `pattern_value` and `pattern_period_ms` ([Boot and shutdown](boot.md)). Thus write each value that your pattern uses.

The driver clamps a period out of range to 300 or 20000. A brightness above 255, a value above 100, a bad colour or an unknown pattern name gives the error `Invalid argument`, and the file keeps its value.

The file `frame` has one value for each LED, separated by spaces. The first value is the button LED. The second value is the front LED, and it is there only when the front LED exists. The front LED has one channel, so its value repeats the brightness in all three bytes. A channel that the driver has not written reads `00`.

Members of the group `gpio` can write each writable file of this page. The udev rule `90-aiy.rules` sets the group and the write bit. Only root can write the file `stage`, and each user can read it. The other files are on the [Buzzer](buzzer.md), [Speech](say.md) and [Boot and shutdown](boot.md) pages.

## Front LED

The front LED (`ktd202x:led4`, the privacy LED of the Vision Bonnet) has one colour. It runs the same patterns as the button LED, independently, with its own files:

| File | Access | Values | Default | Effect |
| :--- | :--- | :--- | :--- | :--- |
| `front_pattern` | read, write | a name from `patterns` | `off` | The running pattern |
| `front_period_ms` | read, write | 300 to 20000 | 3000 | The length of one animation cycle |
| `front_brightness` | read, write | 0 to 255 | 255 | Scales the output of every pattern |
| `front_value` | read, write | 0 to 100 | 0 | The percentage that `level` and `progress` show |

The files follow the rules of the button files. A write to the brightness or the value changes a running pattern at once. A write to `front_pattern` with another name, or a write to `front_period_ms`, starts the animation again from its beginning.

The front LED has no colour files. The patterns run in white, with black as the second colour. The LED shows the luminance of each frame, `(77 R + 151 G + 28 B) / 256`. Thus a pattern of a changing hue, such as `rainbow`, shows as a changing brightness.

The front LED is off after the driver loads. It does not follow the button LED, and the boot stages do not change it. The software that writes `front_pattern` decides which state lights the front LED. When the LED class device is absent, the driver logs one line, and the `front_*` files do not exist.

## LED files

The three colours of the button LED are also the Linux LEDs `ktd202x:led1` (red), `ktd202x:led2` (green) and `ktd202x:led3` (blue). The front LED is `ktd202x:led4`. A write to the `brightness` of one of them, or a trigger that changes it, takes the LED from the pattern:

- An animated pattern stops on its next frame, and `pattern` becomes `off`.
- A static pattern (`solid`, `level`) keeps its name in `pattern`. The next write to a colour, the brightness or the value sets `pattern` to `off`.

A write to `pattern` takes the LED back. For the front LED `ktd202x:led4`, the same rules apply with `front_pattern`, `front_brightness` and `front_value`.

The driver writes each colour with a synchronous LED call. When the LED chip rejects a write, the driver keeps the old value. An animated pattern sends the colour again on its next frame. A static pattern sends it again only at the next change.

## Patterns

| Pattern | Animated | Button LED |
| :--- | :--- | :--- |
| `off` | no | Off |
| `solid` | no | `pattern_color` |
| `pulse` | yes | Eased rise and fall, never fully dark |
| `spin` | yes | A flash with a short fade, once per period |
| `rainbow` | yes | All hues in turn |
| `breathe` | yes | Slow rise and fall from dark |
| `heartbeat` | yes | Two beats per period, the second one weaker |
| `strobe` | yes | A 70 ms flash per period |
| `comet` | yes | A flash with a long fade, once per period |
| `bounce` | yes | Eased rise and fall from dark |
| `chase` | yes | Four short flashes per period |
| `dual-spin` | yes | Two flashes with a short fade per period |
| `wipe` | yes | A sweep from `pattern_color2` to `pattern_color` and back |
| `candle` | yes | The LED flickers |
| `twinkle` | yes | Random flashes from `pattern_color2` to `pattern_color` |
| `rainbow-spin` | yes | Six hues in steps |
| `gradient` | yes | The colour moves from `pattern_color` to `pattern_color2` and back |
| `alternate` | yes | `pattern_color`, then `pattern_color2`, each for half a period |
| `level` | no | A blend: 0 % is `pattern_color2`, 100 % is `pattern_color` |
| `progress` | yes | `level`, with a slow pulse toward `pattern_color` |

When `pattern_color2` is `000000`, `level` makes the brightness proportional to `pattern_value`.

The patterns `candle` and `twinkle` do not use the period. The driver advances each one every 40 ms. In `candle`, each step goes toward a random level. In `twinkle`, each flash starts at a random time.

The [SJ201 pattern page](https://github.com/OpenVoiceOS/mycroft-sj201-dkms/blob/dev/docs/patterns.md) shows what the same names do on a ring of 12 LEDs.

## Module options

Set these options at load time, for example in a file in `/etc/modprobe.d/`.

| Option | Default | Effect |
| :--- | :--- | :--- |
| `boot_animation` | `1` | Starts `pulse` at probe. `0` keeps the LED dark |
| `boot_color` | `0x001040` | The value of `pattern_color` at probe |
| `led_red` | `ktd202x:led1` | The name of the red LED class device |
| `led_green` | `ktd202x:led2` | The name of the green LED class device |
| `led_blue` | `ktd202x:led3` | The name of the blue LED class device |
| `led_front` | `ktd202x:led4` | The name of the front LED class device |

The driver updates an animated pattern every 40 ms. Each update writes only the channels that changed, over I2C.

---
[← Install](install.md) · [Home](index.md) · [Buzzer →](buzzer.md)
