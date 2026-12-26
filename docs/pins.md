# Pins
<!-- agent-hint
covers: which Pi pin or bonnet device each function uses, and its Linux interface
source: overlays/, driver/leds-ktd202x.c, driver/aiy-io-i2c.c, driver/aiy-vision.c, driver/aiy-patterns.c
generated: no
verify: python3 docs/check_examples.py
see: boot.md
-->

This page maps each function of the bonnet to its connection and to the Linux interface that the drivers give.

| Function | Connection | Linux interface |
| :--- | :--- | :--- |
| Button | Pi GPIO23, input, pull-up, active low | Input device `aiy-button` (`gpio-keys`), key `KEY_VOICECOMMAND` |
| Buzzer | Pi GPIO22, output, passive buzzer | `pwm-gpio` and the `aiy-buzzer` node (`aiy-buzzer` overlay) |
| Button LED, red | KTD2026 channel 1, I2C address 0x30 | `/sys/class/leds/ktd202x:led1` |
| Button LED, green | KTD2026 channel 2 | `/sys/class/leds/ktd202x:led2` |
| Button LED, blue | KTD2026 channel 3 | `/sys/class/leds/ktd202x:led3` |
| Privacy LED (front) | KTD2026 channel 4, one colour, 0 to 255 | `/sys/class/leds/ktd202x:led4` and the `front_*` files ([Patterns](patterns.md#front-led)) |
| Bonnet MCU | I2C address 0x51 | `aiy-io-i2c`, with GPIO, PWM and ADC child devices |
| Vision processor | SPI0 with chip select on Pi GPIO8, and Pi GPIO6, GPIO13, GPIO26 | `aiy-vision`, device `/dev/vision_spicomm` |

The reset line of the vision processor is GPIO 7 of the bonnet MCU.

The four PWM channels of the bonnet MCU (`pwm-aiy-io`) do not drive the buzzer.

The buzzer is passive. A constant level gives no sound, so it needs a square wave at the tone frequency.

---
[← Speech](say.md) · [Home](index.md) · [Boot and shutdown →](boot.md)
