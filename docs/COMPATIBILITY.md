# Spa compatibility tracker

Compatibility is tracked per model and hardware revision, not per brand. Similar-looking panels are a lead, not proof of electrical or protocol compatibility.

| Brand | Model / revision | Status | Evidence |
| --- | --- | --- | --- |
| Avenli | Project author's spa (model number pending) | Field-tested | V1.9.1 on ESP32-S3 SuperMini; some status bits and fault codes remain unknown |
| Avenli | Second pump (model / revision pending) | Partial — alternate protocol | Valid RX frames, panel byte 2 = 0x00; mainboard byte 2 = 0x00/0x06. V1.9.2 alternate profile pending field validation. |
| Jilong | Pending | Candidate — untested | Possible shared platform |
| JLeisure | Pending | Candidate — untested | Possible shared platform |
| Wave Spa | Pending | Candidate — untested | Similar-looking panel |
| Dellonda | Pending | Candidate — untested | Similar-looking panel |
| CosySpa | Pending | Candidate — untested | Possible shared replacement panel |
| Seizeen | Pending | Candidate — untested | Similar-looking panel |

## Validation checklist

For each exact model and hardware revision:

- [ ] Record brand, model number, production year (if known), panel and mainboard part numbers.
- [ ] Compare panel photographs and numbered connector contacts.
- [ ] Verify connector pinout: pin 1 +5 V, pin 2 DATA, pin 3 GND; verify 3.3 V data levels and supply suitability before connecting.
- [ ] Confirm passive capture of both directions: four-byte frames, pulse timing, additive checksum and temperature encoding (see [protocol notes](PROTOCOL.md)).
- [ ] Verify original panel operation with Home Assistant control disabled.
- [ ] Verify temperature readings and setpoint, then heating, filtration and bubbles individually under safe supervised conditions.
- [ ] Compare reported status bits with actual operation and document any differences.
- [ ] Assess restart and communication-loss behavior safely; never deliberately defeat original protections.
- [ ] Record ESP32 board, firmware version, observations and any limitations.

Only promote a model to field-tested after documented successful functional testing. Partial results are welcome and should be marked as such. Field-tested does not mean safety-certified.

## Submit a compatibility report

Open a [GitHub issue](https://github.com/lennert1986/avenli-spa/issues/new?title=Compatibility%20report) with the following information:

```text
Brand:
Model / year:
Panel part number:
Mainboard part number:
Connector / measured signal levels:
ESP32 board:
Firmware version:
Panel and connector photos:
Display-to-main HEX frames:
Main-to-display HEX frames:
Functions tested:
Issues / unknown bits:
```

Do not publish serial numbers, credentials or personal information. Read the [disclaimer](../DISCLAIMER.md) and [hardware guide](HARDWARE.md) before installation. Do not connect unverified hardware or bypass safety protections.
