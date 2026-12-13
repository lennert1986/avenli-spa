# Protocol research notes · V1.9.1

This document describes observed signal behavior, not an official Avenli protocol specification.

## Physical framing

- Proprietary pulse-width-encoded link between the original control panel and mainboard.
- Idle HIGH; header LOW ~2.88 ms, then HIGH ~6.02 ms.
- 32 data bits / four bytes, MSB first. Data bit is encoded in the **LOW pulse length**.
- Short LOW (~360–580 μs): 0. Long LOW (~1230–1420 μs): 1. Suggested decoder threshold ~900 μs, measured on the tested hardware.
- Checksum: `byte3 = (byte0 + byte1 + byte2) & 0xFF`.
- Approximate cycle ~210 ms. The V1.9.1 notes indicate ~48 ms display frame, ~110 ms pause, ~45 ms mainboard frame and ~5 ms pause.

## Display → mainboard

Example observed frame: `62 10 55 C7`.

| Field | Observation | Confidence |
|---|---|---|
| Byte 0 | Requested temperature/setpoint | Confirmed |
| Byte 1 bit 0 (0x01) | Bubbles command | Confirmed |
| Byte 1 bit 1 (0x02) | Pump command | Provisional |
| Byte 1 bit 2 (0x04) | Heater command | Provisional |
| Byte 1 bit 4 (0x10) | Setpoint encoded in Fahrenheit when set | Strong hypothesis in V1.9.1 |
| Byte 1 bits 3, 5–7 | Not assigned | Unknown |
| Byte 2 | 0x55 in captured frames | Role unknown |
| Byte 3 | Additive checksum | Confirmed |

## Mainboard → display

Examples: `0B B1 00 BC` (11°C frame) and `33 B9 00 EC` (51°F frame).

| Field | Observation | Confidence |
|---|---|---|
| Byte 0 | Water-temperature data | Confirmed |
| Byte 1 bit 0 | Bubbles active | Confirmed |
| Byte 1 bit 1 | Pump active | Provisional |
| Byte 1 bit 2 | Heater active | Provisional |
| Byte 1 bit 3 | 1=°F, 0=°C frame | Confirmed from paired 11/51 and 25/77 observations |
| Byte 1 bits 4, 5, 7 | Seen active together with bubbles | Meaning unknown |
| Byte 1 bit 6 | Not seen active | Unknown |
| Byte 2 | 0x00 in captured frames | Role unknown |
| Byte 3 | Additive checksum | Confirmed |

## Data integrity and safety

Do not overwrite unknown flags when implementing a packet patch. Preserve unmodified bytes and dynamically changing bits. Recalculate checksum after any change. Never alter mainboard temperature measurements to fake safe values.

The ESP32 bridge is not a substitute for the manufacturer's overheating protection, flow checks or other protections.

## Reproducible tests needed

1. Capture *before / after* frames for each physical control-panel button.
2. Repeat tests at multiple temperatures and in both °C and °F modes.
3. Associate mainboard status bits with observable pump/heater/bubble states.
4. Capture fault frames under safe, naturally occurring conditions; do not intentionally bypass protections.
5. Record hardware model and firmware version with every capture.

Source: working V1.9.1 archive README and observation logs. Tests have not been independently repeated.
