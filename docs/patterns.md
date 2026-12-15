# Patterns

The `aiy-patterns` driver shows light patterns on the RGB LED of the arcade button. The kernel runs each animation, so one write starts it and no process has to stay alive. The files and the pattern names are the same as in `leds-sj201`.

## Example

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)
echo ff6000 > $D/pattern_color
echo 2000 > $D/pattern_period_ms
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
| `pattern` | read, write | a name | `off` | The running pattern |
| `pattern_color` | read, write | `RRGGBB`, also `#RRGGBB` or `0xRRGGBB` | module option `boot_color` | The main colour |
| `pattern_color2` | read, write | `RRGGBB`, also `#RRGGBB` or `0xRRGGBB` | `000000` | The second colour |
| `pattern_period_ms` | read, write | 300 to 20000 | 3000 | The length of one animation cycle |
| `pattern_brightness` | read, write | 0 to 255 | 255 | Scales the output of every pattern |
| `pattern_value` | read, write | 0 to 100 | 0 | The percentage that `level` and `progress` show |
| `frame` | read | `RRGGBB` for the button LED, then `RRGGBB` for the front LED | — | The colours that the driver last sent to the LEDs |

Every file reads back the last state that the driver sent. The files `stage` and `say` read back too: see [Boot](boot.md) and [Speech](say.md).

The file `frame` has one value for each LED, separated by spaces, with a newline at the end. The first value is the button LED. The second value is the front LED, and it is present only when the front LED exists. The front LED has one channel, so its value repeats the brightness in all three bytes. A LED that the driver has not written yet reads `000000`.

The driver clamps a period out of range to 300 or 20000. A brightness above 255, a value above 100, a bad colour or an unknown pattern name gives the error `Invalid argument`, and the file keeps its value.

The sound files are on the [Buzzer](buzzer.md) page.

## Front LED

The front LED (`ktd202x:led4`, the privacy LED of the Vision Bonnet) has one colour. It runs the same patterns as the button LED, independently, with its own files:

| File | Access | Values | Default | Effect |
| :--- | :--- | :--- | :--- | :--- |
| `front_pattern` | read, write | a name from `patterns` | `off` | The running pattern |
| `front_period_ms` | read, write | 300 to 20000 | 3000 | The length of one animation cycle |
| `front_brightness` | read, write | 0 to 255 | 255 | Scales the output of every pattern |
| `front_value` | read, write | 0 to 100 | 0 | The percentage that `level` and `progress` show |

The files follow the rules of the button files: a write to the brightness or the value changes a running pattern at once, and a write to `front_pattern` or `front_period_ms` restarts the animation. A write to the `brightness` of `ktd202x:led4` sets `front_pattern` to `off` on the next frame.

The front LED has no colour files. The patterns run in white (`pattern_color` is `ffffff`, `pattern_color2` is `000000`). The LED shows the luminance of each frame, `(77 R + 151 G + 28 B) / 256`. A pattern of a changing hue, such as `rainbow`, shows as a changing brightness.

The front LED is off after the driver loads. It never follows the button LED, and `stage` and the boot animation do not change it. The policy that decides which state lights the front LED belongs to the software that writes `front_pattern`. When the LED class device is absent, the driver logs one line, and the `front_*` files do not exist. The module option `led_front` sets the device name.

## LED files

The three colours of the LED are also the Linux LEDs `ktd202x:led1` (red), `ktd202x:led2` (green) and `ktd202x:led3` (blue). A write to the `brightness` of one of them, or a trigger that changes it, stops the pattern on the next frame (`pattern` becomes `off`). The LED files and the patterns do not fight.

The driver writes each colour with a synchronous LED call. When the LED chip rejects a write, the driver keeps the old value. An animated pattern sends the colour again on its next frame. A static pattern, a `say` LED change or a MIDI LED change sends it again only at the next change.

## Patterns

The column "Ring pattern" tells what the pattern does on the 12-LED ring of `leds-sj201`. The column "Button LED" tells what one LED shows.

| Pattern | Animated | Ring pattern | Button LED |
| :--- | :--- | :--- | :--- |
| `off` | no | All LEDs off | Off |
| `solid` | no | All LEDs in `pattern_color` | `pattern_color` |
| `pulse` | yes | Eased pulse, never fully dark | The same |
| `spin` | yes | One LED with a short tail runs around | A flash with a short fade, once per period |
| `rainbow` | yes | The colour wheel turns | All hues in turn |
| `breathe` | yes | Slow rise and fall from dark | The same |
| `heartbeat` | yes | Two beats per period | The same |
| `strobe` | yes | A 70 ms flash per period | The same |
| `comet` | yes | One LED with a long tail runs around | A flash with a long fade, once per period |
| `bounce` | yes | One LED goes to and fro over half the ring | Eased rise and fall from dark |
| `chase` | yes | Every third LED, moving | Four short flashes per period |
| `dual-spin` | yes | Two opposite heads run around | Two flashes with a short fade per period |
| `wipe` | yes | The ring fills, then clears | A sweep from `pattern_color2` to `pattern_color` and back |
| `candle` | yes | Each LED flickers | The LED flickers |
| `twinkle` | yes | Random LEDs flash from `pattern_color2` to `pattern_color` | The same, on one LED |
| `rainbow-spin` | yes | A rainbow arc of 6 LEDs runs around | Six hues in steps |
| `gradient` | yes | A blend of the two colours turns | The colour moves from `pattern_color` to `pattern_color2` and back |
| `alternate` | yes | Odd and even LEDs swap the colours | `pattern_color`, then `pattern_color2`, each for half a period |
| `level` | no | `pattern_value` % of the LEDs in `pattern_color`, the rest in `pattern_color2` | A blend: 0 % is `pattern_color2`, 100 % is `pattern_color` |
| `progress` | yes | `level`, and the next LED pulses | `level`, with a slow pulse toward `pattern_color` |

When `pattern_color2` is `000000`, `level` makes the brightness proportional to `pattern_value`.

## Module options

| Option | Default | Effect |
| :--- | :--- | :--- |
| `boot_animation` | `0` | `1` starts `pulse` at probe |
| `boot_color` | `0x0040ff` | The first value of `pattern_color` |
| `led_red`, `led_green`, `led_blue` | `ktd202x:led1`, `led2`, `led3` | The names of the LED class devices |
| `led_front` | `ktd202x:led4` | The name of the front LED class device |

The driver updates the LED every 40 ms. Each update writes only the channels that changed, over I2C.
