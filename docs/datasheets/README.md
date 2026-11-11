# Datasheets fetched for the firmware

The PDFs themselves are not kept in git (they are large and not ours to redistribute). Fetch them again from the links
if this folder is empty. The project's own copies of the codec, radio module and NANO documents are in `../../../Datasheets/`.

| File | Part | Source | Used to check |
|---|---|---|---|
| `tca9555.pdf` | TI TCA9555 IO expander | https://www.ti.com/lit/ds/symlink/tca9555.pdf | Register numbers, internal 100k pull-ups, 400 kHz |
| `lp5024.pdf` | TI LP5024 LED driver | https://www.ti.com/lit/ds/symlink/lp5024.pdf | Register map, reset and enable behaviour, broadcast address |
| `lis3dh.pdf` | ST LIS3DH accelerometer | https://cdn-shop.adafruit.com/datasheets/LIS3DH.pdf (Adafruit's copy; ST's site refuses plain downloads) | ID value, control bits, 1 mg per count |
| `sh1106.pdf` | Sino Wealth SH1106 OLED controller | https://www.pololu.com/file/0J1813/SH1106.pdf (Pololu's copy) | Command list, charge pump, reset values |

Not fetched:

- **MAX17048 fuel gauge.** Analog Devices' site refuses plain downloads and the mirrors tried were gone. The driver's
  register numbers and scaling were checked against the Linux kernel driver
  (`drivers/power/supply/max17040_battery.c`) instead. If you download the datasheet in a browser, drop it here as
  `max17048.pdf`.
- **Semtech LR2021 chip datasheet.** Needed for milestone 2; to be fetched with the radio driver.
- **Elecrow LR2021 module schematic** (`LR2021_V0.2.pdf`). Read from
  https://github.com/Elecrow-RD/Elecrow-LR2021-LoRa-Module (folder `Eagle_SCH&PCB`). Findings are in `../DECISIONS.md`.
