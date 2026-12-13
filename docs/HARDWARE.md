# Hardware and physical installation

> [!WARNING]
> Read the [full disclaimer and safety warning](../DISCLAIMER.md) before installation. This experimental modification is undertaken at your own risk; never bypass original safety protections.

The working prototype uses an ESP32-S3 SuperMini, small plastic electronics enclosure with cable gland, and 3-contact sealed inline connectors between the original Avenli control panel and mainboard.

## Components and purchase references

| Component | Product photo | Quantity | Purchase link |
| --- | --- | --- | --- |
| 3-pin connector set (male and female, terminals and seals) | <img src="images/3-pin-connector.webp" alt="Three-pin connector set" width="160"> | 1 set | [AliExpress](https://www.aliexpress.com/item/1005008866776095.html) |
| Compact enclosure with two cable glands (listed size: 90 × 35 × 24 mm) | <img src="images/esp32-junction-box.webp" alt="Black enclosure with two cable glands" width="160"> | 1 | [AliExpress](https://www.aliexpress.com/item/1005010004180605.html) |
| ESP32-S3 SuperMini (or classic ESP32 DevKit) | — | 1 | Board of your choice |

Product photos are from the seller listings. Quantities describe the basic prototype; verify connector compatibility, enclosure fit and electrical suitability before ordering. The enclosure IP rating has not been independently verified.

Connector series and enclosure IP rating **have not been independently verified**. Do not claim a certified waterproof installation solely based on appearance or vendor listing.

## Supported microcontrollers

Use an ESP32-S3 or classic dual-core ESP32. ESP8266 and single-core ESP32 variants are not supported. See [why ESP8266 is not supported](../README.md#why-esp8266-is-not-supported) for the timing and architecture rationale.

## Simple plug-in installation

On the tested Avenli spa, the bridge can be installed behind the original control panel using the existing connector. No cutting of the original wiring harness is required when using matching inline connectors.

1. Disconnect the spa from mains power and follow the manufacturer's instructions.
2. Carefully remove the trim frame surrounding the control panel.
3. Release the control panel and carefully lift it to access the connector underneath.
4. Disconnect the original connector and insert the assembled ESP32 bridge between the control panel and the original wiring harness.
5. Secure the enclosure and wiring, restore the original seals and refit the panel and trim frame.
6. Once the installation has been checked and safely reassembled, test normal panel operation with Home Assistant control disabled before enabling remote control.

<img src="images/control-panel-connection.jpg" alt="Original control panel and accessible inline connector" width="360">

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

| Connection | ESP32-S3 SuperMini | Classic ESP32 DevKit |
| --- | --- | --- |
| Existing 5 V supply | 5V input | 5V/VIN input (verify board) |
| Common ground | GND | GND |
| Panel data | GPIO4 | GPIO18 |
| Mainboard data | GPIO5 | GPIO23 |

Before reproducing this wiring, verify both data segments (including idle voltage and pull-ups) are compatible with 3.3 V GPIOs, and verify that the existing 5 V supply can support ESP32 peak current without affecting the original controller. Never connect 5 V to a GPIO. Do not connect an external USB supply simultaneously unless the board's power-path design permits it. The numbered pin assignment for the tested model is documented below; wire colours and compatibility with other models are not verified.

### Original 3-pin connector pinout

The original connectors have numbered contacts. The following pin assignment was reported by the project author for the tested Avenli spa:

| Marked pin | Signal | ESP32 bridge connection |
| --- | --- | --- |
| 1 | +5 V | Pass through to the panel and branch to ESP32 5V/VIN |
| 2 | DATA (3.3 V logic) | Separate panel and mainboard data segments; connect to GPIO4/GPIO5 on ESP32-S3 or GPIO18/GPIO23 on classic ESP32 |
| 3 | GND | Pass through to the panel and branch to ESP32 GND |

Use the molded contact numbers, not wire colours or an assumed viewing orientation. Male and female connector faces may appear mirrored. Verify the assignment and signal voltages on your specific model before connecting the ESP32. Never connect pin 1 to a GPIO.


## Signal GPIOs

| Board | Display side | Mainboard side |
|---|---|---|
| ESP32-S3 SuperMini | GPIO4 | GPIO5 |
| Classic ESP32 DevKit | GPIO18 | GPIO23 |

Both lines are implemented as bidirectional open-drain interfaces in the project firmware. **GPIO voltage must not exceed 3.3 V.** The GPIO table describes ESP32 connections; use the numbered connector pinout above and verify signal, ground and power contacts on the actual hardware.

## Photos

The original working prototype photographs show:
- An ESP32-S3 SuperMini and cable gland fitted to a compact plastic enclosure
- A separated original spa display/control-panel harness and matching 3-pin inline connector
- The connector routed through an enclosure with a perimeter gasket
- A Home Assistant dashboard with bubble, pump/filtration, heater and setpoint controls

### ESP32 and enclosure

<img src="images/esp32-enclosure.jpg" alt="ESP32-S3 SuperMini with compact enclosure and cable gland" width="420">

### Control panel connection

<img src="images/control-panel-connection.jpg" alt="Original control panel and three-contact inline connector" width="420">

### Inline connector inside the spa housing

<img src="images/inline-connector.jpg" alt="Mated inline connector inside the gasketed spa housing" width="420">

### Home Assistant

<img src="images/home-assistant.png" alt="Home Assistant spa controls and temperature sensors" width="340">

The photographs document the prototype, not a certified waterproof or electrical safety installation. The screenshot uses Danish entity names.

## Installation precautions

- Disconnect mains power before opening the spa housing or modifying cables.
- Preserve the original manufacturer's protective grounding, power and safety controls.
- Avoid exposed PCBs or conductive joints inside an enclosure that can accumulate condensation.
- Ensure cable-gland compression, strain relief, appropriate gasket sealing and safe enclosure mounting.
- Consider a normally-closed hardware bypass so display–mainboard signaling survives loss of ESP32 power.
- Test display-only pass-through first; validate communication before enabling Home Assistant overrides.

This is community reverse engineering, not manufacturer installation guidance.
