# Mainboard fault codes and display research

## Observed on the author's alternate protocol pump (2026-12-28)

The user confirmed that the control panel showed E6 before the restart and cleared afterwards. The longer capture contained 931 mainboard frames with byte 2 = 0x06 before restart and 254 with byte 2 = 0x00 afterwards. All 1,185 checksums were valid. Identical temperature and status values were observed on each side:

| Frame | E6 displayed | After E6 cleared |
|---|---|---|
| Celsius | 0E 90 06 A4 | 0E 90 00 9E |
| Fahrenheit | 38 98 06 D6 | 38 98 00 D0 |

Byte 2 remained 0x06 when the bubbles were briefly operated. This confirms 0x06 → E6 and supports 0x00 → no reported fault code on this tested alternate unit; it does not prove that the spa is safe.

## Display verification (2026-12-28)

After testing the seven alarm values with V1.9.6, the user confirmed that
raw value 1 in byte 2 displays E1, raw value 2 displays E2, and so on through raw value 7/E7.
This is a user-reported physical display test of mainboard message byte 2,
not an induced real fault test. Together with the real E6 capture, it
establishes the display-label mapping on the tested alternate unit.
Other mainboard hardware variants and actual trigger conditions remain
unverified.

## Published error descriptions and verified display values

The manufacturer-issued manuals for [Avenli SPA3, page 18](https://www.manualslib.com/manual/2489809/Avenli-Spa3.html?page=18) and [HR17618DK](https://manuals.plus/m/ca109eb21d1bdb376a3410e622172e876c249880e434208bf63c7fc5ccaa14) describe E1, E3, E4, E5 and E6. An [independent Jilong/Avenli touchpad guide](https://www.spaparts.com.au/assets/files/ASP%20Touchpad%20Codes.pdf#page=22) lists E2 and E7 for some other variants. Descriptions are paraphrased; consult the manual for the exact model.

| Display | Description | Raw byte 2 | Evidence |
|---|---|---|---|
| — | No reported fault code | 0x00 | Observed after E6 cleared |
| E1 | Temperature sensor circuit fault | 0x01 | Manufacturer manual; display verified |
| E2 | Temperature/protection sensor fault | 0x02 | Display verified; description from other variants |
| E3 | High water temperature (above 45°C on cited models) | 0x03 | Manufacturer manual; display verified |
| E4 | Water temperature too low (below 2°C on cited models) | 0x04 | Manufacturer manual; display verified |
| E5 | High-temperature protection (above 50°C on cited models) | 0x05 | Manufacturer manual; display verified |
| E6 | Insufficient water pressure/flow for heating | 0x06 | Manufacturer manual and physical panel confirmed on tested alternate unit |
| E7 | Dry-run/insufficient water | 0x07 | Display verified; description from other variants |

Bytes 1–7 were verified on the tested alternate panel. The E2/E7 meanings are model-dependent and are not confirmed as physical fault triggers on this unit. Never intentionally cause a real temperature, flow or dry-run fault to test this table.

## Live diagnostics (V1.9.7)

Under the existing `avenli_bus_v4:` configuration:

```yaml
  mainboard_fault_code:
    name: "Mainboard fejlkode"
  mainboard_fault_raw:
    name: "Mainboard fejlkode rå"
  mainboard_fault_candidate:
    name: "Mainboard fejlkandidat"
  mainboard_c_frame:
    name: "Mainboard C telegram"
  mainboard_f_frame:
    name: "Mainboard F telegram"
```

All are passive. Original checksum-valid mainboard RX frames are observed independently of normal status parsing. C/F classes follow byte 1 bit 3 and expire after five seconds. The raw numeric sensor reports byte 2 only when both recent frame classes agree; otherwise it is unavailable (NaN). The text fault code reports E1–E7 or no reported fault code for the tested alternate protocol mapping; raw values above 7, unverified protocols and missing/mismatched data are explicitly unknown. Real mainboard fault sensors are not populated by synthetic display test frames. The existing candidate sensor remains diagnostic. No native protection, bus transmission, command or heating logic is changed. These diagnostics are not a safety controller.

## Isolated display-only tests

See [display bench](DISPLAY_BENCH.md) and [separate ESPHome firmware](../examples/display-bench.yaml). Never use it on an assembled or operating spa. No mainboard, pump, heater or other power equipment may be connected. Actual display outcomes must be recorded before extending the receiver's mapping beyond the verified range. After the test, set `experimental_panel_alarm_test: false` in the normal configuration.
