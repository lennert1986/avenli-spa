# Fault codes and unknown status bits

**Status: research required.** V1.9.4 adds passive observation but does not provide a verified mapping of Avenli mainboard error codes.

## Live diagnostics (V1.9.4)

Under the existing `avenli_bus_v4:` configuration:

```yaml
  mainboard_fault_candidate:
    name: "Mainboard fejlkandidat"
  mainboard_c_frame:
    name: "Mainboard C telegram"
  mainboard_f_frame:
    name: "Mainboard F telegram"
```

These show the original checksum-valid mainboard RX frames, even if they fail normal temperature/status classification or protocol detection is pending. The C/F labels follow the observed unit flag (byte 1 bit 3). Each frame expires after five seconds without new data. Byte 2 changes involving a nonzero value are logged at INFO even at debug level 0. Existing `main_c_byte2` and `main_f_byte2` numeric sensors remain available.

On an alternate unit, frames `0E 00 06 14` and `38 08 06 46` were observed; **0x06 is only a hypothesis for E6**. If both recent frame classes match 0x06, the diagnostic shows `E6? (0x06, unverified)`. Other nonzero values are unmapped; zero does **not** establish absence of a fault. Missing or disagreeing frame classes are shown explicitly. These entities must not be used as a safety interlock or to override native protection. Record the panel indication and raw frames when a fault occurs naturally. No command, bridge, or heater behavior is changed by the new diagnostics.

## Unresolved protocol fields

| Direction | Field | Current evidence |
|---|---|---|
| Display → mainboard | Byte 1 bits 3, 5, 6, 7 | Unknown / not identified in tested captures |
| Display → mainboard | Byte 2 | Observed 0x55; role unknown |
| Mainboard → display | Byte 1 bits 4, 5, 7 | Seen in conjunction with bubbles; independent meanings not confirmed |
| Mainboard → display | Byte 1 bit 6 | Not observed set |
| Mainboard → display | Byte 2 | Observed 0x00 and 0x06 on alternate unit; role unknown |
| Both | Error codes and fault state signaling | Not mapped |

## Suggested issue template

Include:
- Spa and control-unit model, hardware revisions, firmware versions
- ESP32 board and component version
- Exactly what changed physically (button press, displayed error, heater off, etc.)
- Raw frames **both directions** before/during/after the event
- Checksums, time stamps and `debug_level`
- Whether the finding repeated in independent captures

Do not trigger dangerous faults (overheating, dry-run, bypassed protective sensors) to collect frames. Redact network credentials.
