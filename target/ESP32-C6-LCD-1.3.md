# ESP32-C6-LCD-1.3

The ESP side of this project is being tested with ESP32-C6-LCD-1.3.

## Board

- Waveshare ESP32-C6-LCD-1.3, SKU 33643. The version without headers.
- ESP32-C6FH4 with 4 MB of embedded flash.
- USB is the chip's USB Serial/JTAG, `303a:1001`.

## TF card

The card is on SPI. The C6 has no SD host.

| Setting | Signal | GPIO |
| --- | --- | --- |
| `HXESP_WORM_CARD_CLOCK_PIN` | SCLK | 7 |
| `HXESP_WORM_CARD_DATA_IN_PIN` | MOSI | 6 |
| `HXESP_WORM_CARD_DATA_OUT_PIN` | MISO | 5 |
| `HXESP_WORM_CARD_SELECT_PIN` | CS | 4 |

- The LCD shares SCLK and MOSI. Its chip select is GPIO 14. MISO is the card's
  alone.

## LCD

The LCD is an ST7789V2 showing 240x240 on the card's SPI bus. These values come
from Waveshare's ESP32-C6-LCD-1.3-Test demo for ESP-IDF. The schematic agrees
on the pins. The backlight is switched by an N-channel MOSFET.

| Setting | Signal | GPIO | Level |
| --- | --- | --- | --- |
| `HXESP_WORM_SCREEN_SELECT_PIN` | CS | 14 | |
| `HXESP_WORM_SCREEN_DATA_COMMAND_PIN` | DC | 15 | |
| `HXESP_WORM_SCREEN_RESET_PIN` | RST | 21 | Active low |
| `HXESP_WORM_SCREEN_BACKLIGHT_PIN` | Backlight | 22 | Active high |

| Setting | Value |
| --- | --- |
| y gap | 80 |
| Color inversion | On |
| Color order | RGB |
| Mirror | x and y |
| SPI clock | 12 MHz |
| SPI mode | 0 |

- The demo sets LCMCTRL to 0x80, which stops it inverting MADCTL's MX and BGR
  bits, and then sets MX and BGR. ESP-IDF's driver leaves LCMCTRL at its reset
  value, so the demo's picture takes neither. hxesp_worm mirrors x and y to
  turn it 180 degrees, which moves the panel's 240 rows to the last of the
  ST7789's 320.

## Sources

- https://docs.waveshare.com/ESP32-C6-LCD-1.3
- https://docs.waveshare.com/ESP32-C6-LCD-1.3/Resources-And-Documents
- https://files.waveshare.com/wiki/ESP32-C6-LCD-1.3/ESP32-C6-LCD-1.3_Demo.zip
- https://files.waveshare.com/wiki/ESP32-C6-LCD-1.3/ESP32C6-1.3.pdf
