# Buzzer
<!-- agent-hint
covers: the sound files, each sound pattern, the volume, the mixer controls and the MIDI synth
source: driver/aiy-patterns.c, overlays/aiy-buzzer-overlay.dts
generated: no
verify: python3 docs/check_examples.py
see: say.md
-->

This page tells you how to play sounds and MIDI notes on the buzzer of the bonnet, and how to set the volume.

## Example

```bash
D=$(dirname /sys/bus/platform/drivers/aiy-patterns/*/sound)
echo ok > $D/sound
sleep 1
echo 800 > $D/sound_period_ms
echo heartbeat > $D/sound
sleep 4
echo off > $D/sound
```

A write to `sound` replaces the sound that plays, so the example waits between the writes.

## Hardware

The buzzer is passive and connects to Pi GPIO22. The overlay `aiy-buzzer` makes two devices:

- `pwm-gpio` toggles GPIO22 from a kernel timer (software PWM).
- `aiy-buzzer` is a node with the property `pwms` that points to that PWM.

The `aiy-patterns` driver owns the PWM. It sets the period from the tone and the duty cycle from the volume. Without the node `aiy-buzzer`, the driver has no buzzer.

## Sound files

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
| `ok` | no | 1500 Hz for 80 ms, a 40 ms gap, then 2000 Hz for 120 ms |
| `error` | no | 440 Hz for 200 ms, a 60 ms gap, then 330 Hz for 300 ms |
| `pulse` | yes | A tone that glides from 600 Hz to 1500 Hz and back |
| `heartbeat` | yes | An 880 Hz beep and a 660 Hz beep, at the start of the two `heartbeat` light beats |
| `strobe` | yes | A 40 ms click at 3000 Hz per period |

The sound engine sets the tone every 10 ms at most.

## Volume

The volume has two channels: the melody and the drums. The melody covers the MIDI notes, the sounds, the boot chirp, and the chirps, whistle and trill of [speech](say.md). The drums cover the MIDI drum effects and the consonants of speech. The duty cycle of a tone is `volume / 2` percent, so 100 gives 50 % and 0 is silent.

The module options `volume` and `drum_volume` set the two volumes at load time:

```bash
echo 'options aiy-patterns volume=10 drum_volume=4' | sudo tee -a /etc/modprobe.d/aiy-patterns-midi.conf
```

## MIDI synth

With the module option `midi=1`, the driver registers an ALSA card `AIY Buzzer` with one MIDI output port. The port plays notes on the buzzer, and no daemon is necessary. The option is off by default:

```bash
echo 'options aiy-patterns midi=1' | sudo tee -a /etc/modprobe.d/aiy-patterns-midi.conf
sudo reboot
```

The driver registers the card after the probe. A fault in the card does not stop the LED driver or the boot.

```bash
aplaymidi -l                     # find the port, for example 24:0
aplaymidi -p 24:0 song.mid
amidi -l                         # raw MIDI device, for example hw:1,0,0
amidi -p hw:1,0,0 -S '90 45 64'  # note on A4
amidi -p hw:1,0,0 -S '80 45 00'  # note off
```

`aplaymidi` uses the ALSA sequencer. When `aplaymidi -l` does not show the port, run `sudo modprobe snd-seq-midi`.

The buzzer plays one note at a time. The driver follows these rules:

- The frequency is in equal temperament, with A4 (note 69) at 440 Hz.
- Notes below 100 Hz go up by octaves, and notes above 6000 Hz go down by octaves.
- The pitch bend range is plus or minus 2 semitones.
- Controllers 120 (all sound off) and 123 (all notes off) stop the notes. Controller 121 resets the pitch bend. The system reset byte `FF` resets all.
- The driver holds 16 notes at most. One more note drops the oldest one.
- Channel 10 plays no pitched notes, unless `midi_channel` is 10 and the drums are off.
- Velocity does not change the volume.

When the program closes the port, the buzzer stops.

## Mixer controls

The card `AIY Buzzer` has these mixer controls. The card exists only with `midi=1`. Without it, the module options set the volume. A change applies from the next tone or MIDI message.

| Control | Values | Option | Effect |
| :--- | :--- | :--- | :--- |
| `Melody Playback Volume` | 0 to 100 | `volume` (initial value) | The volume of the melody |
| `Melody Playback Switch` | on, off | none | Off mutes the melody |
| `Drums Playback Volume` | 0 to 100 | `drum_volume` (initial value) | The volume of the drums, independent of the melody |
| `Drums Playback Switch` | on, off | `midi_drums` | On plays channel 10 as drum effects |
| `MIDI LED Mode` | off, note, channel | `midi_led` | What the button LED shows. See [MIDI LED](#midi-led) |
| `MIDI Note Mode` | highest, last, arpeggio | `midi_mode` | The note that sounds when notes overlap |
| `MIDI Channel` | All, 1 to 16 | `midi_channel` | Play only this channel. All plays every channel except 10 |
| `MIDI Arpeggio Step` | 10 to 200 | `midi_arpeggio_ms` | The time of each note in `arpeggio` mode, in ms |

```bash
alsamixer -c AIYBuzzer
amixer -c AIYBuzzer sset 'Melody' 10
amixer -c AIYBuzzer sset 'Drums' 4
amixer -c AIYBuzzer cset name='MIDI Arpeggio Step' 50
sudo alsactl store AIYBuzzer      # keep the values over a reboot
```

The controls `Drums Playback Switch`, `MIDI LED Mode`, `MIDI Note Mode`, `MIDI Channel` and `MIDI Arpeggio Step` use the same variable as their option. Thus a change in one shows in the other. The two volume options only give the initial values. The melody switch starts on.

## Module options

The column "Run time" tells whether root can change the option in `/sys/module/aiy_patterns/parameters/`.

| Option | Values | Default | Run time | Effect |
| :--- | :--- | :--- | :--- | :--- |
| `midi` | 0, 1 | `0` | no | Register the MIDI card |
| `midi_index` | ALSA index | `-2` | no | The card index. -2 takes a free index other than 0, so the card is not the default card |
| `volume` | 0 to 100 | `50` | no | The initial melody volume |
| `drum_volume` | 0 to 100 | `50` | no | The initial drum volume |
| `midi_mode` | `highest`, `last`, `arpeggio` | `highest` | yes | The note that sounds when notes overlap: the highest, the last, or each held note in turn |
| `midi_arpeggio_ms` | 10 to 200 | `30` | yes | The time of each note in `arpeggio` mode |
| `midi_channel` | 0 to 16 | `0` | yes | Play only this channel. 0 plays all channels except 10. A value above 16 matches no channel |
| `midi_led` | `off`, `note`, `channel` | `off` | yes | Light the button LED with the notes. See [MIDI LED](#midi-led) |
| `midi_drums` | 0, 1 | `0` | yes | Play channel 10 as drum effects, and sound the consonants of speech |

For a song with many tracks, use `midi_channel` to play only the melody track. The mode `highest` plays the top note of all channels.

## MIDI LED

With `midi_led` set to `note` or `channel`, the LED shows the note that sounds. The velocity of the note gives the level, and `pattern_brightness` scales it. When no note is held, the LED is off.

| Value | Hue |
| :--- | :--- |
| `off` | The LED does not show notes |
| `note` | The pitch class: C is red, and the hue turns through the 12 notes of the octave |
| `channel` | The MIDI channel of the note: 16 steps around the colour wheel, channel 1 red |

The values `0` and `n` mean `off`. The values `1` and `y` mean `note`.

The LED shows notes only while `pattern` is `off`. A running pattern or boot stage keeps the LED. A write to an LED file in `/sys/class/leds` stays until a note changes the value of that channel.

```bash
echo channel | sudo tee /sys/module/aiy_patterns/parameters/midi_led
```

## MIDI drums

With `midi_drums=1`, a note on channel 10 starts a short effect that takes the buzzer, for each value of `midi_channel`. When the effect ends, the melody note sounds again.

| Note | Effect |
| :--- | :--- |
| 35, 36 (kick) | Pitch drop from 160 Hz to 50 Hz in 50 ms |
| 41, 43, 45, 47, 48, 50 (toms) | Pitch drop to 50 Hz in 50 ms, from 100 Hz (note 41) to 235 Hz (note 50) |
| 38, 40 (snare) | Noise for 70 ms |
| 42, 44 (closed hat) | High noise for 15 ms |
| 46 (open hat) | High noise for 60 ms |
| 49, 51, 52, 53, 55, 57, 59 (crash, ride) | High noise for 150 ms |
| other notes | Noise for 8 ms |

The pitch changes every 0.7 ms. Noise takes each pitch from a 16-bit LFSR. Velocity does not change the sound. With `midi_led` set to `note` or `channel`, each hit flashes the LED white, and the velocity sets the level.

## Timing

A tone change reaches GPIO22 about 2 ms after the event. Thus arpeggio steps shorter than 10 ms do not sound as separate notes.

The MIDI port and the sound patterns use the same buzzer, so the last change of tone wins.

---
[← Patterns](patterns.md) · [Home](index.md) · [Speech →](say.md)
