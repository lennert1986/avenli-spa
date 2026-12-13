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

## Wiring (signal lines)

| ESP32 board | Control panel side | Mainboard side |
|---|---|---|
| ESP32-S3 SuperMini | GPIO4 | GPIO5 |
| ESP32 DevKit | GPIO18 | GPIO23 |

**This table is *not* the spa connector pinout.** Identify supply, ground and communication conductors with measurements, not wire colours. GPIOs tolerate **3.3 V only**. See [hardware documentation](docs/HARDWARE.md).

## Installation

The verified source release is V1.9.1. Use the complete `avenli-spa-V1.9.1.zip` source distribution for the ESPHome component and example YAML. The code files are being prepared for publishing under `my_components/avenli_bus_v4/`; this repository README is the initial documentation commit.

Once the source is published, the supported local configuration is:

```yaml
external_components:
  - source:
      type: local
      path: my_components
    components:
      - avenli_bus_v4
```

ESPHome's cloud/GitHub source installation will be documented **after the full component code is committed and tested**.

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
