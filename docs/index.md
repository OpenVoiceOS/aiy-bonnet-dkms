# aiy-bonnet-dkms documentation
<!-- agent-hint
covers: the reading order of the docs and one line for each page
source: docs/
generated: no
verify: python3 docs/check_examples.py
see: ../README.md
-->

With these drivers, a user in the group `gpio` shows a light pattern or plays a sound with one write to a file.

The [README](../README.md) gives the install steps and the quickstart.

## Pages

| Page | What you get there |
| :--- | :--- |
| [Install](install.md) | Install the modules, the overlays and the units, get the firmware, and check the result |
| [Patterns](patterns.md) | The sysfs files, the front LED and each light pattern |
| [Buzzer](buzzer.md) | The buzzer overlay, the sound patterns, the volume and the MIDI synth |
| [Speech](say.md) | The `say` file: droid-like chatter from a text, the sound rules and the mixer |
| [Pins](pins.md) | The Raspberry Pi pins and the bonnet devices that the drivers use |
| [Boot and shutdown](boot.md) | The button LED as a boot progress light, and the shutdown pattern |
