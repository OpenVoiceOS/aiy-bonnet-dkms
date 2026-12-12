# Buzzer

The buzzer of the bonnet is passive and connects to Pi GPIO22. The overlay `aiy-buzzer` makes two devices:

- `pwm-gpio` toggles GPIO22 from a kernel high-resolution timer (software PWM).
- `aiy-buzzer` is a node with the property `pwms` that points to that PWM.

The `aiy-patterns` driver owns the PWM. It sets the period from the tone and the duty cycle from the `volume` option. Without the node `aiy-buzzer`, the driver has no buzzer, and a write to `sound` gives the error `No such device`.

## Volume

The volume has two channels: the melody and the drums. Melody covers the MIDI notes and all other tones (sounds and boot chirp). Drums cover the MIDI drum effects. The duty cycle of a tone is `volume / 2` percent, so 100 gives the maximum 50 % and 0 is silent. A change applies from the next tone.

## Mixer controls

With `midi=1`, the ALSA card `AIY Buzzer` has these mixer controls. Each control that matches an option reads and writes the same variable as the option, so a change in one shows in the other. A change applies from the next tone or MIDI message.

| Control | Values | Option | Effect |
| :--- | :--- | :--- | :--- |
| `Melody Playback Volume` | 0 to 100 | `volume` (initial) | The volume of the melody |
| `Melody Playback Switch` | on, off | none | Off mutes the melody |
| `Drums Playback Volume` | 0 to 100 | `drum_volume` (initial) | The volume of the drums. It does not depend on the melody volume |
| `Drums Playback Switch` | on, off | `midi_drums` | On plays channel 10 as drum effects. Off plays no drum effects, and channel 10 is silent unless `MIDI Channel` is 10 |
| `MIDI LED Mode` | Off, Note, Channel | `midi_led` | What the button LED shows. See [MIDI LED](#midi-led) |
| `MIDI Note Mode` | highest, last, arpeggio | `midi_mode` | The note that sounds when notes overlap |
| `MIDI Channel` | All, 1 to 16 | `midi_channel` | Play only this channel. All plays every channel except 10 |
| `MIDI Arpeggio Step Playback Volume` | 10 to 200 | `midi_arpeggio_ms` | The time of each note in `arpeggio` mode, in ms |

`alsamixer -c <card>` shows the volumes, the switches and the enumerated controls. A plain integer control without `Volume` or `Switch` in its name shows only in `amixer`, so the arpeggio step has `Playback Volume` in its name. Its value is a time in ms, not a level.

```bash
amixer -c AIYBuzzer sset 'Melody' 10
amixer -c AIYBuzzer sset 'Drums' 4
sudo alsactl store AIYBuzzer      # keep the values over a reboot
```

The module options `volume` and `drum_volume` (0 to 100, default 50, set at load time only) give the initial values of the volume controls. The melody switch starts on. `alsactl restore` at boot sets the stored values. Without `midi=1`, the options are the only volume setting.

```bash
echo 'options aiy-patterns volume=10 drum_volume=4' | sudo tee -a /etc/modprobe.d/aiy-patterns-midi.conf
```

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

## MIDI synth

With the module option `midi=1`, the `aiy-patterns` driver registers an ALSA card `AIY Buzzer` with one MIDI output port. The port plays notes on the buzzer. No daemon is necessary. The option is off by default. The driver registers the card after the probe, so a fault in the card does not stop the LED driver or the boot.

```bash
aplaymidi -l                     # find the port, for example 24:0
aplaymidi -p 24:0 song.mid
amidi -l                         # raw MIDI device, for example hw:1,0,0
amidi -p hw:1,0,0 -S '90 45 64'  # note on A4
amidi -p hw:1,0,0 -S '80 45 00'  # note off
```

`aplaymidi` uses the sequencer client of the module `snd-seq-midi`. Load it with `modprobe snd-seq-midi` when `aplaymidi -l` does not show the port.

The buzzer plays one note at a time. The driver does these steps:

- Note on and note off: the frequency is in equal temperament, with A4 (note 69) at 440 Hz.
- Notes below 100 Hz go up by octaves, and notes above 6000 Hz go down by octaves. Thus a bass line stays audible.
- Pitch bend: plus or minus 2 semitones.
- Controllers 120 (all sound off) and 123 (all notes off) stop the notes. Controller 121 resets the pitch bend. The system reset byte `FF` resets all.
- Channel 10 (drums) is ignored.
- Velocity does not change the volume. The mixer controls set the volume for all notes.

When the last program closes the port, the buzzer stops.

### Module options

These options can change at run time, in `/sys/module/aiy_patterns/parameters/`.

| Option | Values | Default | Effect |
| :--- | :--- | :--- | :--- |
| `midi` | 0, 1 | 0 | Register the MIDI card. Set it at load time only |
| `midi_mode` | `highest`, `last`, `arpeggio` | `highest` | The note that sounds when notes overlap: the highest note, the last note, or each held note in turn |
| `midi_arpeggio_ms` | 10 to 200 | 30 | The time of each note in `arpeggio` mode |
| `midi_channel` | 0 to 16 | 0 | Play only this channel. 0 plays all channels except 10 |
| `midi_led` | `off`, `note`, `channel` | `off` | Light the button LED with the notes. See [MIDI LED](#midi-led) |
| `midi_drums` | 0, 1 | 0 | Play channel 10 as drum effects. See [MIDI drums](#midi-drums) |
| `volume` | 0 to 100 | 50 | The initial melody volume. Set it at load time only. See [Volume](#volume) |
| `drum_volume` | 0 to 100 | 50 | The initial drum volume. Set it at load time only |
| `midi_index` | ALSA index | -2 | The card index. -2 uses any free index except 0, so the card does not become the default sound card |

For a song with many tracks, use `midi_channel` to play only the melody track, or `midi_mode=highest` to play the top note of all tracks.

### MIDI LED

With `midi_led` set to `note` or `channel`, the LED shows the note that sounds. The velocity of the note gives the level, and `pattern_brightness` scales it. When no note is held, the LED is off.

| Value | Hue |
| :--- | :--- |
| `off` | The LED does not show notes. This is the default |
| `note` | The pitch class: C is red, and the hue turns through the 12 notes of the octave |
| `channel` | The MIDI channel of the note that sounds: 16 steps around the colour wheel, channel 1 red |

The values `0` and `n` mean `off`. The values `1` and `y` mean `note`. Reading the option returns the name of the mode.

The LED shows notes only while the `pattern` is `off`. A running pattern or boot stage keeps the LED, and the notes do not change it. This keeps the boot stages and the ready state unchanged. When a note ends, the driver does not restore a pattern, because none ran. A write to an LED file in `/sys/class/leds` takes the LED from the driver until the next note.

```bash
echo channel | sudo tee /sys/module/aiy_patterns/parameters/midi_led
```

### MIDI drums

With `midi_drums=1`, a note on channel 10 starts a short effect that takes over the buzzer. When the effect ends, the melody note that sounded before resumes. Channel 10 does not play pitched notes. With `midi_drums=0`, channel 10 is silent, or plays pitched notes when `midi_channel` is 10.

| Note | Effect |
| :--- | :--- |
| 35, 36 (kick) | Pitch drop from 160 Hz to 50 Hz in 50 ms |
| 41, 43, 45, 47, 48, 50 (toms) | Pitch drop to 50 Hz in 50 ms, from 100 Hz (note 41) to 235 Hz (note 50) |
| 38, 40 (snare) | Noise for 70 ms |
| 42, 44 (closed hat) | High noise for 15 ms |
| 46 (open hat) | High noise for 60 ms |
| 49, 51, 52, 53, 55, 57, 59 (crash, ride) | High noise for 150 ms |
| other notes | Noise tick of 8 ms |

The pitch changes every 0.7 ms. Noise uses a 16-bit LFSR to pick each pitch. The buzzer has one tone, so the velocity does not change the sound. With `midi_led` set to `note` or `channel`, each hit flashes the LED white, and the velocity sets the level.

### Timing

A tone change reaches GPIO22 approximately 2 ms after the event (measured on a Pi Zero, with outliers to 12 ms). An arpeggio step of less than 10 ms does not sound as separate notes.

The tones of the MIDI port and the sound patterns go to the same buzzer, so the last one wins.
