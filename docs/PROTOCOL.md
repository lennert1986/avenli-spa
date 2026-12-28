# Protocol research notes · V1.9.1–V1.9.9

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
| Byte 2 | 0x00 in normal captures; 0x01–0x07 display E1–E7 on tested alternate model | Real E6 captured; E1–E7 display labels user-verified; other variants unknown |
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

## Alternate Avenli pump (observed 2026-12-28)

Logs with HA control disabled: panel `28 06 00 2E`, `28 00 00 28`; main-C `0E 06 00 14`, `0E 00 06 14`; main-F `38 0E 00 46`, `38 08 06 46`. All checksums valid. Byte 2 is 0x00 instead of 0x55 in panel frames; mainboard byte 2 changes from 0x00 to 0x06. The panel-side byte 2 remains unmapped; mainboard byte 2 = 0x06 was later correlated with the physical panel showing E6, and 0x00 after it cleared. The panel values suggest 40 C, but alternate functions and status interpretation still need testing.

Use `protocol_variant: auto` (default), or explicitly set `alternate` for this pump. Alternate decoding accepts plausible Celsius mainboard data independent of byte 2 and publishes status from byte 1 provisionally. Only plausible alternate command frames with byte 2 = 0x00 are eligible for patching. Byte 2 is never modified. The existing additive checksum is checked before interpreting any data and recalculated after patching. Raw diagnostics expose each byte of checksum-valid, non-poll RX frames by direction/unit flag.

The original and alternate hardware must be tested with HA control disabled first. Check actual physical behavior, including changing panel setpoint and switching Celsius/Fahrenheit, before enabling control. One earlier crash report identified a CPU0 interrupt watchdog timeout in a different firmware build; root cause remains unresolved. No ISR or watchdog changes are made in V1.9.2.

## Automatic detection (V1.9.3)

Auto mode requires three consecutive checksum-valid original panel frames with plausible setpoints and a matching byte 2 (0x55 legacy, 0x00 alternate). Unrecognized frames or bad checksums reset the candidate streak. Once detected, the selection is locked until restart; HA control is refused before detection. Manual `legacy` and `alternate` remain available. Mainboard traffic is not used to select the profile. Alternate C/F observation: `68 10 00 78` (104 F = 40 C), `26 00 00 26` (38 C). Bit 4 in panel byte 1 matches legacy. This does not establish all function mappings or safety certification.

## Fault code observations (V1.9.8)

See [fault-code evidence](ERROR_CODES.md) for the observed E6 correlation, user-verified E1–E7 display labels, and documented manufacturer error descriptions. The production bridge never modifies or synthesizes mainboard fault bytes. Temporary test transmitters were removed after the display mapping was verified.

## V1.9.9 receiver and transmitter deadlines

Timing acceptance uses both measured header LOW (2.2–3.6 ms) and HIGH (5–7 ms). Data LOW is either 250–700 µs or 1050–1700 µs (ambiguous intermediate widths are rejected); HIGH is 250–700 µs. A partial data frame expires after a 4 ms gap or 100 ms total. A missing edge or ring overflow invalidates the partial frame. RX timestamps are captured at the edge, not at decode time. These limits are provisional based on captures from the tested hardware.

The store-and-forward software TX timer detects early/late callbacks (−20/+150 µs), and the independent decoder task checks progress (10 ms) and total duration (100 ms). A timing failure releases the bus and requests pass-through. This is not a hardware watchdog or an acknowledgement mechanism. A completely stalled CPU or an interrupt storm can still prevent software recovery. Test on isolated hardware before enabling connected control.

## V1.9.10 watchdog synchronization

The decoder watchdog now checks atomic timestamps before acquiring the transmitter guard and rechecks under ownership. Ordinary polls must not compete with the higher-priority one-shot timer callback. Diagnostic `TXFAULT` distinguishes early/late callbacks, timer-arm failures and watchdog deadlines; the existing timing bounds are unchanged.

## V1.9.11-RMT experimental transmitter

A frame is encoded as 33 hardware RMT low/high symbol pairs (header plus 32 bits), at 1 MHz. The RMT route is inverted: peripheral zero at idle and end of transaction releases the physical open-drain line. Original GPIO forwarding remains selected outside each TX. During TX the original GPIO interrupt captures physical readback, independently checking alternating edges and the known pulse widths. Unexpected/missing edges, driver failures or deadlines detach the peripheral and disable further TX until restart. A complete waveform is not a mainboard acknowledgement.
