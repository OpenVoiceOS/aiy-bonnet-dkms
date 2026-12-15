# Pins

| Function | Connection | Linux interface |
| :--- | :--- | :--- |
| Button | Pi GPIO23, input, pull-up, active low | Input device `aiy-button` (`gpio-keys`), key `KEY_VOICECOMMAND` |
| Buzzer | Pi GPIO22, output, passive buzzer | `pwm-gpio` and the `aiy-buzzer` node (`aiy-buzzer` overlay) |
| Button LED, red | KTD2026 channel 1, I2C address 0x30 | `/sys/class/leds/ktd202x:led1` |
| Button LED, green | KTD2026 channel 2 | `/sys/class/leds/ktd202x:led2` |
| Button LED, blue | KTD2026 channel 3 | `/sys/class/leds/ktd202x:led3` |
| Privacy LED (front) | KTD2026 channel 4, one colour, 0 to 255 | `/sys/class/leds/ktd202x:led4`, patterns through the `front_*` files ([Patterns](patterns.md#front-led)) |
| Bonnet MCU | I2C address 0x51 | `aiy-io-i2c`, with GPIO, PWM and ADC child devices |
| Vision processor | SPI0 CS0, Pi GPIO6, GPIO13, GPIO26 | `aiy-vision` |

The PWM channels of the bonnet MCU (`/sys/class/pwm/pwmchip0` without the buzzer overlay) do not drive the buzzer.

The buzzer is passive. A constant level gives no sound; it needs a square wave at the tone frequency.
