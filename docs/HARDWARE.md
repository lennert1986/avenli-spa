# Hardware and physical installation

The working prototype uses an ESP32-S3 SuperMini, small plastic electronics enclosure with cable gland, and 3-contact sealed inline connectors between the original Avenli control panel and mainboard.

## Components and purchase references

- [Three-contact inline connectors (AliExpress product 1005008866776095)](https://www.aliexpress.com/item/1005008866776095.html)
- [Small enclosure (AliExpress product 1005010004180605)](https://www.aliexpress.com/item/1005010004180605.html)
- ESP32-S3 SuperMini or classic ESP32 DevKit.

Connector series and enclosure IP rating **have not been independently verified**. Do not claim a certified waterproof installation solely based on appearance or vendor listing.

## Signal GPIOs

| Board | Display side | Mainboard side |
|---|---|---|
| ESP32-S3 SuperMini | GPIO4 | GPIO5 |
| Classic ESP32 DevKit | GPIO18 | GPIO23 |

Both lines are implemented as bidirectional open-drain interfaces in the project firmware. **GPIO voltage must not exceed 3.3 V.** The above is not a connector pin assignment. Signal, ground and power contacts must be verified by electrical measurement and reference to the actual hardware.

## Photos

The original working prototype photographs show:
- An ESP32-S3 SuperMini and cable gland fitted to a compact plastic enclosure
- A separated original spa display/control-panel harness and matching 3-pin inline connector
- The connector routed through an enclosure with a perimeter gasket
- A Home Assistant dashboard with bubble, pump/filtration, heater and setpoint controls

The images will be added to `docs/images/` after safe media upload.

## Installation precautions

- Disconnect mains power before opening the spa housing or modifying cables.
- Preserve the original manufacturer's protective grounding, power and safety controls.
- Avoid exposed PCBs or conductive joints inside an enclosure that can accumulate condensation.
- Ensure cable-gland compression, strain relief, appropriate gasket sealing and safe enclosure mounting.
- Consider a normally-closed hardware bypass so display–mainboard signaling survives loss of ESP32 power.
- Test display-only pass-through first; validate communication before enabling Home Assistant overrides.

This is community reverse engineering, not manufacturer installation guidance.
