# Speech

The file `say` makes the buzzer chatter like a toy droid. It does not say real words. The driver turns the letters of a text into short chirps, hisses, clicks and hums. The same text always sounds the same. A read of `say` returns the last text that was written, or an empty line.

```bash
echo "hello there?" > /sys/bus/platform/drivers/aiy-patterns/*/say
```

The file has mode 0640. Members of the group `gpio` can read and write it, and other users cannot, because the last text can be private. The udev rule sets the group `gpio` and adds the group write bit.

## Input

- A text has at most 256 bytes. A longer text gives the error `Invalid argument`. One trailing newline does not count.
- The driver ignores case. It ignores every byte that is not an ASCII letter, a space, or one of the marks `, . ; : ? !`. Digits and non-ASCII bytes make no sound.
- A new write replaces the text that plays. A write without sound (an empty line or a line of ignored bytes) stops the speech.

## Rules

A word is a run of letters. The driver hashes the lowercase letters of the word with FNV-1a. The hash sets the pitch, the length and the glide direction of each sound in the word, so the same word always sounds the same.

| Letters | Sound | Length | Channel |
| :--- | :--- | :--- | :--- |
| A run of `a e i o u y` | One chirp. The pitch depends on the first vowel of the run: `i` 2600 Hz, `y` 2300 Hz, `e` 2000 Hz, `a` 1500 Hz, `o` 1100 Hz, `u` 800 Hz. The hash changes the pitch by up to 10 % and glides it up or down by 30 % | 60 to 140 ms. Each extra vowel in the run adds 10 ms | Melody |
| `s z c x j`, and `sh` | Hiss: noise from 3000 to 6000 Hz | 20 to 40 ms | Drums |
| `t k p b d g q` | Click: noise from 200 to 2000 Hz | 8 ms | Drums |
| `m n l r w v f h` | Hum: a steady tone from 150 to 299 Hz | 30 ms | Drums |

| Mark | Effect |
| :--- | :--- |
| space, tab, newline | Pause of 40 ms |
| `,` | Pause of 120 ms |
| `.` `;` `:` | Pause of 250 ms |
| `?` | Rising whistle, 900 Hz to 2700 Hz in 180 ms, then a pause of 250 ms |
| `!` | Fast trill between 2400 Hz and 3200 Hz in 100 ms, then a pause of 250 ms |

Pauses do not add up: the longest one wins. Pauses at the start and the end of a text are dropped. Noise uses the same 16-bit LFSR as the MIDI drums and changes pitch every 0.7 ms.

## Mixer

Speech plays through the same tone path as the other sounds.

- Vowel chirps, the whistle and the trill follow `Melody Playback Volume` and `Melody Playback Switch`.
- Hisses, clicks and hums follow `Drums Playback Volume` and `Drums Playback Switch` (the option `midi_drums`). With the drums switch off, the consonants are silent.

With the switches off, the driver still runs the timing, so the LED flashes.

## LED

With `midi_led` set to `note` or `channel`, the button LED flashes with the sounds, while the `pattern` is `off`. With `off`, the LED does not change.

| Sound | Colour |
| :--- | :--- |
| Chirp, whistle, trill | `note`: one hue per vowel. `channel`: one hue per word number (16 steps, then they repeat) |
| Hiss, click, hum | White at half level |
| Pause | Off |

`pattern_brightness` scales the colours. The front LED does not change.

## Buzzer ownership

While a text plays, speech owns the buzzer. Tones of `sound` and MIDI notes do not reach the buzzer, and speech wins. When the text ends, the buzzer is silent. A sound that repeats resumes at its next tick. A MIDI note that is still held sounds again at the next note event.

The speech has ended when the PWM of the buzzer is disabled. A read of `say` returns the last text, not the state of the speech.
