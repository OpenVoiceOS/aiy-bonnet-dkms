# Speech
<!-- agent-hint
covers: the say file, the sound that each letter makes, the mixer and the LED flashes
source: driver/aiy-patterns.c:say_parse, driver/aiy-patterns.c:say_step, driver/90-aiy.rules
generated: no
verify: python3 docs/check_examples.py
see: pins.md
-->

The file `say` makes the buzzer chatter like a toy droid. It does not say real words. The driver turns the letters of a text into short chirps, hisses, clicks and hums. The same text always sounds the same.

## Example

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/pattern)
echo "hello there?" > $D/say
```

At the default settings, only the vowel chirps, the `?` whistle and the `!` trill sound. To hear the consonants too, turn the drums on:

```bash
echo 1 | sudo tee /sys/module/aiy_patterns/parameters/midi_drums
```

## The file

The file `say` has mode 0640. The udev rule sets the group `gpio` and adds the group write bit. Thus members of `gpio` can read and write it, and other users cannot. A read returns the last text that was written, or an empty line. It does not tell whether the speech still plays.

- A text has at most 256 bytes. A longer text gives the error `Invalid argument`. One trailing newline does not count.
- The driver ignores case. It keeps ASCII letters, spaces and the marks `, . ; : ? !`. A tab or a line break counts as a space.
- The driver ignores every other byte, such as a digit or a non-ASCII letter. An ignored byte does not split a word.
- A write replaces the text that plays. A write without sound, such as an empty line, stops the speech.

## Rules

A word is a run of letters. The driver hashes the lowercase letters of the word with FNV-1a. The hash sets the pitch, the length and the glide direction of its sounds, so the same word sounds the same.

| Letters | Sound | Length | Channel |
| :--- | :--- | :--- | :--- |
| A run of `a e i o u y` | One chirp. The first vowel of the run sets the pitch: `i` 2600 Hz, `y` 2300 Hz, `e` 2000 Hz, `a` 1500 Hz, `o` 1100 Hz, `u` 800 Hz. The hash changes the pitch by up to 10 %. The chirp glides from that pitch to a pitch 30 % higher, or from the higher pitch down to it | 60 to 140 ms. Each extra vowel adds 10 ms, up to 140 ms | Melody |
| `s z c x j`, and `sh` | Hiss: noise from 3000 to 6000 Hz | 20 to 40 ms | Drums |
| `t k p b d g q` | Click: noise from 200 to 2000 Hz | 8 ms | Drums |
| `m n l r w v f h` | Hum: a steady tone from 150 to 299 Hz | 30 ms | Drums |

| Mark | Effect |
| :--- | :--- |
| space | Pause of 40 ms |
| `,` | Pause of 120 ms |
| `.` `;` `:` | Pause of 250 ms |
| `?` | Rising whistle, 900 Hz to 2700 Hz in 180 ms, then a pause of 250 ms |
| `!` | Fast trill between 2400 Hz and 3200 Hz for 100 ms, then a pause of 250 ms |

Pauses do not add up: the longest one wins. The driver drops pauses at the start and the end of a text. Noise comes from a 16-bit LFSR and changes pitch every 0.7 ms.

## Mixer

Speech uses the same volumes as the other sounds ([Buzzer](buzzer.md#volume)).

- Vowel chirps, the whistle and the trill follow `Melody Playback Volume` and `Melody Playback Switch`.
- Hisses, clicks and hums follow `Drums Playback Volume` and `Drums Playback Switch`. The switch is the option `midi_drums`, which is off by default.

The mixer controls exist only with `midi=1`. A muted channel keeps its timing.

## LED

With `midi_led` set to `note` or `channel`, the button LED flashes with the sounds while `pattern` is `off`. This also works without `midi=1`. With `off`, the LED does not change.

| Sound | Colour |
| :--- | :--- |
| Chirp, whistle, trill | `note`: one hue per vowel. `channel`: one hue per word, in 16 steps that repeat |
| Hiss, click, hum | White at half level |
| Pause | Off |

`pattern_brightness` scales the colours. The front LED does not change.

## Buzzer ownership

While a text plays, speech owns the buzzer. The tones of `sound` and the MIDI notes do not reach it. When the text ends, the buzzer is silent. After the speech, the driver sends a tone only when its pitch differs from the last pitch before the speech. Thus a repeating sound or a held MIDI note with that same pitch stays silent until the pitch changes.

---
[← Buzzer](buzzer.md) · [Home](index.md) · [Pins →](pins.md)
