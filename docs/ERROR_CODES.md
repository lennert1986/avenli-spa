# Fault codes and unknown status bits

**Status: research required.** V1.9.1 does not provide a verified mapping of Avenli mainboard error codes.

## Unresolved protocol fields

| Direction | Field | Current evidence |
|---|---|---|
| Display → mainboard | Byte 1 bits 3, 5, 6, 7 | Unknown / not identified in tested captures |
| Display → mainboard | Byte 2 | Observed 0x55; role unknown |
| Mainboard → display | Byte 1 bits 4, 5, 7 | Seen in conjunction with bubbles; independent meanings not confirmed |
| Mainboard → display | Byte 1 bit 6 | Not observed set |
| Mainboard → display | Byte 2 | Observed 0x00; role unknown |
| Both | Error codes and fault state signaling | Not mapped |

## Suggested issue template

Include:
- Spa and control-unit model, hardware revisions, firmware versions
- ESP32 board and V1.9.1 component version
- Exactly what changed physically (button press, displayed error, heater off, etc.)
- Raw frames **both directions** before/during/after the event
- Checksums, time stamps and `debug_level`
- Whether the finding repeated in independent captures

Do not trigger dangerous faults (overheating, dry-run, bypassed protective sensors) to collect frames. Redact network credentials.
