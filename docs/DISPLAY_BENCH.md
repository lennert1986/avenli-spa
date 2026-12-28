# Isolated display-only fault tester (experimental)

**Never load this firmware on the live spa bridge.** This is a separate device
with no mainboard interface, no bridged traffic, and no pump, heater or bubble
control. Use an isolated, disconnected low-voltage panel on a bench. Verify
the connector pinout, actual supply voltage, signal voltage and level
interface before connecting; do not power the tester/panel through a live
spa control board. Do not connect any mains-powered spa equipment.

The ESP32-S3 example uses dedicated bench GPIO6 for RX and GPIO7 for
open-drain TX through a verified compatible interface. Do not assume the
panel connector is 3.3 V. Review the [original electrical warnings](../DISCLAIMER.md).
The tester responds only to plausible checksum-valid requests from the
standalone panel, waits approximately 100 ms after RX completion, and
alternates synthetic C/F replies. The response timing and display startup
behavior remain **unverified on hardware**. First check the waveforms on an
oscilloscope with the panel disconnected, and verify that the output idles
released/high. If the panel sends no valid request the tester sends nothing.

## Use

1. Copy [display-bench.yaml](../examples/display-bench.yaml) and
   [display-bench.h](../examples/display-bench.h) together into a separate
   ESPHome project for a spare ESP32-S3. Compile/validate before use.
2. Select **Test byte 2 (decimal)**, 0–255. Start is explicit, never automatic
   at boot; the selected value is latched at start. The test stops after
   15 seconds or by pressing Stop. No further frames are sent after stopping
   (an already-started frame can finish).
3. Observe the actual isolated panel; record displayed code, beeps and LEDs.
   Do not assume any byte is verified by the synthetic transmission alone.
4. Repeat for 0, 1, 2, 3, 4, 5, 6, 7 and any other research values.
   Do not induce a physical fault on the real spa.
5. Remove the test firmware/hardware from the bench before reconnecting
   the original display to the production setup.

The simulated replies use captured temperatures 14°C / 56°F and fixed
status bytes 0x90 / 0x98 (all three known actuator bits clear).
Only byte 2 and the additive checksum vary. The table is a **test plan**,
not a verified mapping.

| Raw decimal | C reply | F reply | Observed on isolated panel |
|---|---|---|---|
| 0 | 0E 90 00 9E | 38 98 00 D0 | pending |
| 1 | 0E 90 01 9F | 38 98 01 D1 | pending |
| 2 | 0E 90 02 A0 | 38 98 02 D2 | pending |
| 3 | 0E 90 03 A1 | 38 98 03 D3 | pending |
| 4 | 0E 90 04 A2 | 38 98 04 D4 | pending |
| 5 | 0E 90 05 A3 | 38 98 05 D5 | pending |
| 6 | 0E 90 06 A4 | 38 98 06 D6 | pending (E6 observed on real mainboard) |
| 7 | 0E 90 07 A5 | 38 98 07 D7 | pending |

Reference: [ESPHome remote transmitter](https://esphome.io/components/remote_transmitter/)
and [remote receiver](https://esphome.io/components/remote_receiver/).
Bench pulse construction and checksum tests run with the normal host
protocol suite; this is not a full ESPHome compile or hardware test.
