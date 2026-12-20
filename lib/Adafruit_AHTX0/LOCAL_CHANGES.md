# Local AHTX0 driver

Based on Adafruit AHTX0 2.0.6, copied from the project's installed dependency.
Original source: https://github.com/adafruit/Adafruit_AHTX0
The original BSD license is retained in license.txt.

This project uses this local copy instead of the registry dependency so the
timeout fix survives dependency reinstalls.

- All three BUSY waits in begin() and getEvent() have a 500 ms deadline.
- A failed status read (0xFF) immediately returns false.
- Calibration verification also rejects a failed status read.
- Unsigned elapsed-time arithmetic handles millis() rollover.

Wire's 100 ms transaction timeout remains necessary: an in-progress status read
can extend the BUSY deadline by up to one transaction timeout. The 500 ms limit
applies to each BUSY wait, not the entire initialization or measurement call.
