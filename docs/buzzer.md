# Buzzer

The buzzer of the bonnet is passive and connects to Pi GPIO22. The overlay `aiy-buzzer` makes two devices:

- `pwm-gpio` toggles GPIO22 from a kernel high-resolution timer (software PWM).
- `pwm-beeper` uses that PWM and is an input device that plays `EV_SND` events.

The `aiy-patterns` driver sends its tones to the first input device that can play `SND_TONE`.

## Sound files

The files are in the same directory as the pattern files: `D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/sound)`.

| File | Access | Values | Default | Effect |
| :--- | :--- | :--- | :--- | :--- |
| `sounds` | read | names | — | The names of all sounds, separated by spaces |
| `sound` | read, write | a name | `off` | The playing sound |
| `sound_period_ms` | read, write | 300 to 20000 | 1000 | The length of one cycle of a repeating sound |

A write to `sound` starts the sound from its beginning, also when it is the same sound. A one-shot sound sets `sound` back to `off` when it ends. When no buzzer is present, a write to `sound` gives the error `No such device`.

## Sounds

| Sound | Repeats | Tone |
| :--- | :--- | :--- |
| `off` | — | Silence |
| `beep` | no | 2000 Hz for 150 ms |
| `chirp` | no | A sweep from 1000 Hz to 3000 Hz in 160 ms |
| `ok` | no | 1500 Hz for 80 ms, then 2000 Hz for 120 ms |
| `error` | no | 440 Hz for 200 ms, then 330 Hz for 300 ms |
| `pulse` | yes | A tone that glides from 600 Hz to 1500 Hz and back |
| `heartbeat` | yes | 880 Hz and 660 Hz beeps at the times of the `heartbeat` light pattern |
| `strobe` | yes | A 40 ms click at 3000 Hz per period |

The sound engine changes the tone every 10 ms at most.

## Example

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/sound)
echo ok > $D/sound
echo 800 > $D/sound_period_ms
echo heartbeat > $D/sound
echo off > $D/sound
```

## Direct tones

A program can also play a tone through the input device. Find it by name:

```bash
grep -l pwm-beeper /sys/class/input/input*/name
```

Write an `EV_SND` event with the code `SND_TONE` and the frequency in Hz as the value to its `/dev/input/eventN` file. The value 0 stops the tone. The tones of `aiy-patterns` and the tones of a program go to the same buzzer, so the last one wins.
