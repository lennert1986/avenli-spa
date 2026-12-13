# Avenli SPA · ESPHome Bridge

**Version:** 1.9.1 (working field installation) · **Status:** experimental hardware integration

An ESP32 sits between the original Avenli spa control panel and mainboard. It forwards the manufacturer's proprietary pulse-based communication and exposes temperature, bubble, filtration and heating controls to Home Assistant through ESPHome.

> **Safety:** This is an unofficial community project, not affiliated with Avenli. Work near water and electrical equipment requires appropriate precautions. The ESP32 is inline with a control signal; loss of power can interrupt communication. An independently designed fail-safe bypass is recommended. Never rely on this integration as a safety controller.

## What works in the field-tested V1.9.1

- Original control panel retained; ESP32 bidirectional bridge
- Home Assistant setpoint slider; bubble, pump/filtration and heat switches
- Mainboard water-temperature and status sensors
- Automatic fallback to transparent pass-through on detected communication faults
- Tested with **ESP32-S3 SuperMini**; a **classic ESP32 DevKit** example is also provided in the source archive
- Protocol reverse engineering: 4-byte packets, additive checksum, Celsius/Fahrenheit frames

Not all mainboard status bits or fault codes are known. Status mappings for pump and heating are provisional pending more tests.

## Installation photos and Home Assistant

| ESP32-S3 SuperMini installation | Home Assistant controls |
| --- | --- |
| <img src="docs/images/esp32-enclosure.jpg" alt="ESP32-S3 SuperMini and compact enclosure" width="320"> | <img src="docs/images/home-assistant.png" alt="Home Assistant spa controls and sensors" width="320"> |

See the [hardware installation guide](docs/HARDWARE.md#photos) for additional connector and control panel photographs.

## Wiring (signal lines)

| ESP32 board | Control panel side | Mainboard side |
|---|---|---|
| ESP32-S3 SuperMini | GPIO4 | GPIO5 |
| ESP32 DevKit | GPIO18 | GPIO23 |

**This table is *not* the spa connector pinout.** Identify supply, ground and communication conductors with measurements, not wire colours. GPIOs tolerate **3.3 V only**. See [hardware documentation](docs/HARDWARE.md).

## Installation

The verified source release is V1.9.1. Use the complete `avenli-spa-V1.9.1.zip` source distribution for the ESPHome component and example YAML. The original V1.9.1 implementation is published under `components/avenli_bus_v4/`. All three component source files have been verified against the field-tested archive using matching Git blob hashes. **GitHub-source compilation and hardware validation have not yet been rerun.**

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

- [Protocol notes and known bits](docs/PROTOCOL.md)
- [Hardware, connectors and enclosure](docs/HARDWARE.md)
- [Known unknowns and errors](docs/ERROR_CODES.md)
- [Development history](CHANGELOG.md)

## Contributions

Please include your spa model, ESP32 board, firmware version, relevant HEX frames and controlled observations when reporting new bits. Do **not** post passwords, API keys, identifiable network details or unsafe electrical procedures.

[Project repository](https://github.com/lennert1986/avenli-spa) · [Open issues](https://github.com/lennert1986/avenli-spa/issues)
