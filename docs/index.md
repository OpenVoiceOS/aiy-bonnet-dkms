# aiy-bonnet-dkms documentation

The package installs the drivers of the Google AIY Vision Bonnet and the `aiy-patterns` driver. Any user in the group `gpio` can then show a light pattern on the button LED or play a sound on the buzzer with one write to a file.

## Pages

| Page | What you get there |
| :--- | :--- |
| [Install](install.md) | Install the modules, the overlays and the units, get the firmware, and check the result |
| [Patterns](patterns.md) | The sysfs files, each light pattern, and how it maps the `leds-sj201` ring patterns to one LED |
| [Buzzer](buzzer.md) | The buzzer overlay, the sound patterns, and direct tones through the input device |
| [Pins](pins.md) | The Raspberry Pi pins and the bonnet devices that the drivers use |
| [Boot and shutdown](boot.md) | The button LED as a boot progress light, and the shutdown pattern |
