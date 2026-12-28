# Avenli & Compatible Spas – ESPHome / Home Assistant Integration

**Version:** 1.9.12-RMT (experimental hardware TX branch; E1–E7 display mapping verified on tested alternate unit) · **Status:** experimental hardware integration

An ESP32 sits between the original Avenli spa control panel and mainboard. It forwards the manufacturer's proprietary pulse-based communication and exposes temperature, bubble, filtration and heating controls to Home Assistant through ESPHome.

> [!WARNING]
> **DISCLAIMER & SAFETY WARNING — USE AT YOUR OWN RISK.** This unofficial experimental project is provided without warranty. It is not a certified safety controller and is not approved by Avenli. Electrical work near water can cause serious injury, fire or property damage. Never bypass original safety protections. ESP32 failure can interrupt communication. Read the [full disclaimer and safety requirements](DISCLAIMER.md) before installation or use. Liability is limited only to the extent permitted by applicable law.

## What works in the field-tested V1.9.1

- Original control panel retained; ESP32 bidirectional bridge
- Home Assistant setpoint slider; bubble, pump/filtration and heat switches
- Mainboard water-temperature and status sensors
- Automatic fallback to transparent pass-through on detected communication faults
- Tested with **ESP32-S3 SuperMini**; a **classic ESP32 DevKit** example is also provided in the source archive
- Protocol reverse engineering: 4-byte packets, additive checksum, Celsius/Fahrenheit frames

Not all mainboard status bits or fault codes are known. Status mappings for pump and heating are provisional pending more tests.

## Supported and potentially compatible spa brands

| Brand | Compatibility |
| --- | --- |
| Avenli | Field-tested on the project author's spa |
| Jilong | Candidate — untested |
| JLeisure | Candidate — untested |
| Wave Spa | Candidate — untested |
| Dellonda | Candidate — untested |
| CosySpa | Candidate — untested |
| Seizeen | Candidate — untested |

Several brands appear to use similar control panels or possibly share an OEM platform. Identical appearance does not establish electrical or protocol compatibility. The author's original Avenli installation is field-tested; a second Avenli pump has been captured with a different byte 2 and is pending validation.

Own one of these spas? Help us identify compatible models by submitting model numbers, panel photos and protocol observations. See the [compatibility tracker and validation checklist](docs/COMPATIBILITY.md).

## Protocol variants (V1.9.3)

The second Avenli pump sends panel byte 2 = `0x00` rather than `0x55`. The variant is automatically detected by default. You may set it explicitly in your YAML:

```yaml
avenli_bus_v4:
  # ... existing pins and entities ...
  protocol_variant: auto
```

- `auto` (default): lock to a variant after three consecutive checksum-valid panel frames of the same plausible type. HA control is refused until detected; the bridge remains passive. The selection stays locked until restart.
- `legacy`: original V1.9.1 packet filters; manual override for the original pump.
- `alternate`: observed panel byte 2 = 0x00; mainboard byte 2 may vary. Celsius setpoint/status decoding and command mapping need supervised hardware validation. The alternate Celsius/Fahrenheit panel fields have been observed to match the legacy interpretation (40 C / 104 F); functional and status bits still require validation.

Optional raw RX byte sensors are diagnostic values, not verified error codes on every variant. See [protocol notes](docs/PROTOCOL.md). Do not rely on unverified status bits for safety or unattended automation.

## Experimental hardware sender (V1.9.13-RMT)

Only use the `v1.9.11-rmt` branch to compile this prototype. The main branch retains V1.9.10. The entire 4-byte waveform plus header is pre-encoded into 33 RMT symbols, with a single finite transmission; no FreeRTOS timer is required per pulse. The GPIO matrix returns to the original software output after each transmission. During TX a separate edge capture checks physical readback, not acknowledgement by the mainboard. A collision, timing mismatch, driver fault or timeout detaches RMT immediately in the decoder task and prevents re-use until restart; the native bridge resumes. RMT initialization failure also leaves native pass-through only. V1.9.12-RMT and later log `RMTINIT` with the exact failing stage, ESP error and GPIO pad state after API reconnect; it explicitly verifies the open-drain pad after driver allocation.

This branch is experimental. Verify idle level, open-drain electrical behavior, logic analyzer pulse/timing measurements and mainboard feedback on isolated hardware before enabling connected control. Do not bypass mainboard safety protections. It is not a solution to an independently occurring ESP32 watchdog or power reset.

## Communication health (V1.9.9–V1.9.10)

- Validate both header pulses, alternating edges, short/long LOW widths, inter-bit HIGH widths, and the original checksum. Incomplete frames expire after 4 ms without an edge or 100 ms total. Overflow discards the partial frame and resynchronizes.
- Decoding uses ISR timestamps and a bounded per-cycle edge budget; rapid-edge capture is limited. Native pass-through still mirrors original traffic, including alarms.
- HA control requires recent recognized panel and Celsius mainboard data. Two seconds without either, repeated malformed frames or collisions, RX overflow, or a TX timing/timeout failure requests a return to native pass-through. A TX timeout releases the open-drain pin; no fake acknowledgement or automatic re-enable.
- Actual temperature and pump/bubbles/heater binary feedback becomes unknown after two seconds without a valid Celsius status. The panel setpoint is also invalidated when stale. HA automations must require fresh positive feedback, not infer flow from the command switch alone.
- `HEALTH` reports timing errors, partial-frame timeouts, capture resyncs, rapid edges, TX timing/timeout errors and busy callbacks every five seconds with debug level 1. `tx sent` means local transmission completed, not an acknowledgement from the mainboard.
- V1.9.10 checks atomic TX timestamps before acquiring the watchdog lock, avoiding normal-poll contention with the one-shot callback. On sender fallback, `TXFAULT` reports the reason, step and measured offset. `HEALTH` reports peak early/late callback offsets and the last ESP-IDF boot reset reason, including after an API reconnect.
- Timing limits are based on captured telegrams, not an official protocol specification. The software timer and GPIO interrupt bridge remain experimental; an ISR-level watchdog reset cannot be prevented or diagnosed conclusively by these changes alone. Native fault decoding has not been altered. No heater or pump operation is verified by host tests.

## Mainboard fault diagnostics (V1.9.8)

Optional `mainboard_c_frame`, `mainboard_f_frame` and `mainboard_fault_candidate` text sensors expose original checksum-valid mainboard telegrams in Home Assistant. They work in passive and HA-control modes, independently of temperature/status decoding. On the author's alternate-protocol spa, simultaneous byte 2 = 0x06 matched a real panel E6; 0x00 was observed after it cleared. The user then confirmed that test bytes 1–7 display E1–E7. Optional `mainboard_fault_code` and `mainboard_fault_raw` expose those mappings from real RX frames; values above 7 and other variants remain unknown. Synthetic display tests do not confirm the physical trigger conditions for every fault. Zero is not proof of safe operation. See [fault-code evidence and YAML configuration](docs/ERROR_CODES.md).

## Upgrading from V1.9.6/V1.9.7

The experimental alarm-generation code, bench firmware and their test documentation have been removed from the current source. Delete `experimental_panel_alarm_test` and any associated template number/button from your ESPHome YAML before compiling V1.9.9. The earlier alarm test is preserved in Git history, not in the current firmware. Mainboard fault detection and optional passive diagnostics are unchanged.

## Why ESP8266 is not supported

This project targets dual-core ESP32 boards (ESP32-S3 and classic dual-core ESP32). **There will be no ESP8266 version.**

The Avenli protocol is timing-sensitive: individual pulses must be captured, forwarded and decoded with microsecond-level timing while Wi-Fi, ESPHome and Home Assistant communication continue to operate.

- **Core 0:** a dedicated high-priority FreeRTOS decoder task handles bus processing.
- **Core 1:** the ESPHome application loop handles Home Assistant integration and entity updates.
- GPIO edge interrupts and ESP32 high-resolution timers support pulse capture, forwarding and telegram transmission.

The ESP8266 has only one CPU core and lacks the ESP32-specific peripherals and software interfaces used by this implementation. Wi-Fi and application processing would compete with timing-sensitive bus operations on the same core. Porting the firmware would require substantial redesign and separate reliability validation, rather than a simple YAML change.

Dual-core operation helps separate workloads but does not guarantee hard real-time behavior; Wi-Fi and system tasks can still introduce latency. Single-core ESP32 variants (such as ESP32-C3 and ESP32-S2) are also outside the supported hardware scope.

For reliable operation and maintainability, development will focus on dual-core ESP32 hardware.

## Installation photos and Home Assistant

| ESP32-S3 SuperMini installation | Home Assistant controls |
| --- | --- |
| <img src="docs/images/esp32-enclosure.jpg" alt="ESP32-S3 SuperMini and compact enclosure" width="320"> | <img src="docs/images/home-assistant.png" alt="Home Assistant spa controls and sensors" width="320"> |

See the [hardware installation guide](docs/HARDWARE.md#photos) for additional connector and control panel photographs.

## Hardware & shopping list

| Component | Product photo | Quantity | Purchase link |
| --- | --- | --- | --- |
| 3-pin connector set (male and female, terminals and seals) | <img src="docs/images/3-pin-connector.webp" alt="Three-pin connector set" width="160"> | 1 set | [AliExpress](https://www.aliexpress.com/item/1005008866776095.html) |
| Compact enclosure with two cable glands (listed size: 90 × 35 × 24 mm) | <img src="docs/images/esp32-junction-box.webp" alt="Black enclosure with two cable glands" width="160"> | 1 | [AliExpress](https://www.aliexpress.com/item/1005010004180605.html) |
| ESP32-S3 SuperMini (or classic ESP32 DevKit) | — | 1 | Board of your choice |

Product photos are from the seller listings. Quantities describe the basic prototype; verify connector compatibility, enclosure fit and electrical suitability before ordering. The enclosure IP rating has not been independently verified.

See the [hardware guide](docs/HARDWARE.md) for installation details.

## Simple plug-in installation

On the tested Avenli spa, the bridge can be installed behind the original control panel using the existing connector. No cutting of the original wiring harness is required when using matching inline connectors.

1. Disconnect the spa from mains power and follow the manufacturer's instructions.
2. Carefully remove the trim frame surrounding the control panel.
3. Release the control panel and carefully lift it to access the connector underneath.
4. Disconnect the original connector and insert the assembled ESP32 bridge between the control panel and the original wiring harness.
5. Secure the enclosure and wiring, restore the original seals and refit the panel and trim frame.
6. Once the installation has been checked and safely reassembled, test normal panel operation with Home Assistant control disabled before enabling remote control.

<img src="docs/images/control-panel-connection.jpg" alt="Original control panel and accessible inline connector" width="360">

The procedure describes the tested model; panel attachment and connector layout may differ on other models. Do not force the trim or panel, and do not compromise seals or original safety protections.

## Wiring and power supply

```text
Original panel            ESP32 bridge              Spa mainboard
+5V --------------------------+-------------------------- +5V
                              |
                             5V/VIN

GND --------------------------+-------------------------- GND
                              |
                             GND

DATA -------- GPIO4 [ESP32-S3 SuperMini] GPIO5 ----------- DATA
```

The prototype uses the existing 5 V supply and common ground from the spa harness. Power and ground pass through to the original panel; only the data conductor is separated into two independent segments. The ESP32 board is powered through its designated 5 V input, not its 3.3 V pin. The two data segments connect directly to separate GPIOs in the reported 3.3 V signaling installation.

| ESP32 board | Control panel side | Mainboard side |
|---|---|---|
| ESP32-S3 SuperMini | GPIO4 | GPIO5 |
| ESP32 DevKit | GPIO18 | GPIO23 |

Before reproducing this wiring, verify both data segments (including idle voltage and pull-ups) are compatible with 3.3 V GPIOs, and verify that the existing 5 V supply can support ESP32 peak current without affecting the original controller. Never connect 5 V to a GPIO. Do not connect an external USB supply simultaneously unless the board's power-path design permits it. The numbered pin assignment for the tested model is documented below; wire colours and compatibility with other models are not verified. See [hardware documentation](docs/HARDWARE.md).

### Original 3-pin connector pinout

The original connectors have numbered contacts. The following pin assignment was reported by the project author for the tested Avenli spa:

| Marked pin | Signal | ESP32 bridge connection |
| --- | --- | --- |
| 1 | +5 V | Pass through to the panel and branch to ESP32 5V/VIN |
| 2 | DATA (3.3 V logic) | Separate panel and mainboard data segments; connect to GPIO4/GPIO5 on ESP32-S3 or GPIO18/GPIO23 on classic ESP32 |
| 3 | GND | Pass through to the panel and branch to ESP32 GND |

Use the molded contact numbers, not wire colours or an assumed viewing orientation. Male and female connector faces may appear mirrored. Verify the assignment and signal voltages on your specific model before connecting the ESP32. Never connect pin 1 to a GPIO.


## Installation

The original field-tested source release is V1.9.1. V1.9.9 adds timing/structure validation, bounded decoding, a TX deadline and communication-loss recovery to the V1.9.8 baseline. The current component lives under `components/avenli_bus_v4/`. The V1.9.6 alarm experiment verified E1–E7 display labels on the author's alternate panel. The latest complete firmware build and long-term reliability validation remain outstanding.

ESPHome can now load the component directly from GitHub:

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/lennert1986/avenli-spa
      ref: main
    components:
      - avenli_bus_v4
```

Use the full sanitized examples in [`examples/esp32-s3-supermini.yaml`](examples/esp32-s3-supermini.yaml) or [`examples/esp32-devkit.yaml`](examples/esp32-devkit.yaml), and populate your private `secrets.yaml` using [`examples/secrets.yaml.example`](examples/secrets.yaml.example). Pin to a release tag after verification rather than tracking `main` for long-term deployments.

### Never commit live credentials

Replace example ESPHome `api.encryption.key` and fallback AP passwords. Keep Wi-Fi credentials in local `secrets.yaml`, which must not be tracked. If the example keys were ever deployed, rotate them before publishing.

## Documentation

- [Spa compatibility tracker](docs/COMPATIBILITY.md)

- [Disclaimer and safety warning](DISCLAIMER.md)

- [Protocol notes and known bits](docs/PROTOCOL.md)
- [Hardware, connectors and enclosure](docs/HARDWARE.md)
- [Known unknowns and errors](docs/ERROR_CODES.md)
- [Development history](CHANGELOG.md)

## Contributions

Please include your spa model, ESP32 board, firmware version, relevant HEX frames and controlled observations when reporting new bits. Do **not** post passwords, API keys, identifiable network details or unsafe electrical procedures.

[Project repository](https://github.com/lennert1986/avenli-spa) · [Open issues](https://github.com/lennert1986/avenli-spa/issues)

V1.9.13-RMT uses the RMT completion callback rather than polling the driver, and detects sustained rapid GPIO IRQs before mirroring or echo capture. A storm masks both IRQs briefly, releases the bus, discards buffered data, invalidates feedback and disables HA control until restart; passive bridging resumes on a sampled quiet bus. A noisy or stuck bus may remain masked. This changes recovery behavior, not native mainboard protection. Keep the LED at 48 RMT symbols, or omit it during isolated bench diagnosis. The interrupt watchdog root cause has not been confirmed.
