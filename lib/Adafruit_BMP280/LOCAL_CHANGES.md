# Local BMP280 driver

Based on the project's installed Adafruit BMP280 Library 2.6.8.
Original source: https://github.com/adafruit/Adafruit_BMP280_Library
Original copyright and license notices are retained in the source and README.md.

- Check the result of each 24-bit I2C/SPI measurement read.
- Return NAN from readTemperature() or readPressure() on communication failure.
- Stop pressure compensation if its prerequisite temperature read fails, so stale
  t_fine is never used for a successful-looking pressure measurement.

The public API and successful-read compensation formulas are unchanged.
Initialization returns false if the factory calibration block cannot be read.
This local copy keeps the fix across PlatformIO dependency reinstalls.
