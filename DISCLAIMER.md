# Disclaimer and safety warning

## Unofficial experimental project

Avenli SPA ESPHome Bridge is an independent, experimental open-source reverse-engineering project. It is not affiliated with, endorsed, approved or certified by Avenli or the original equipment manufacturer. It is not a safety controller or a certified replacement for any original equipment.

## No warranty and limitation of liability

The software and accompanying documentation are provided AS IS, without warranty of any kind, express or implied, as described in the [MIT License](LICENSE). No guarantee is made regarding reliability, accuracy, compatibility, fitness for a particular purpose, uninterrupted operation or safe operation of a modified spa.

Installation, modification, use and automation are undertaken at the user's own risk. To the fullest extent permitted by applicable law, the authors, copyright holders and contributors disclaim liability for claims, losses, damages and costs arising from the project or its use, including personal injury, electric shock, fire, overheating, water damage, property damage, equipment failure, loss of communication, software defects and unintended activation of heating, filtration or bubbles.

Nothing in this disclaimer excludes or limits liability or rights that cannot lawfully be excluded or limited under applicable law.

## Electrical and installation safety

- Water and electrical equipment present serious hazards. Disconnect mains power before opening or modifying equipment. Have electrical work performed by a suitably qualified person where required.
- Preserve all original protective devices, grounding, temperature limits, flow protections and other manufacturer safety functions. Never bypass them.
- Verify supply voltage, available current, signal levels, connector pinout, insulation, enclosure suitability and moisture protection for the specific installation. Product photographs and purchase links do not establish certification or compatibility.
- The inline ESP32 can interrupt communication if it loses power, crashes or fails. Software fallback is not an independent hardware safety mechanism. Consider a suitably engineered fail-safe hardware bypass.
- Modifications may affect manufacturer warranty, conformity approvals and insurance coverage. Check applicable requirements before modifying equipment.

## Operation and automation

- The installer and operator are responsible for assessing risks, validating operation and maintaining the installation.
- Test original panel operation and fault behavior before enabling remote control. Do not rely on Home Assistant, Wi-Fi, software status indications or this bridge for safety-critical functions.
- Unknown protocol bits and fault codes remain. Incorrect status indications, missed commands and unintended behavior are possible.
- Follow the manufacturer's instructions, including operating limits and supervision requirements. Do not automate unattended operation where prohibited by those instructions. Verify that heating, filtration and bubbles can operate safely under the intended conditions.
- Automated bubble or filtration routines do not replace cleaning, disinfection or water treatment.

If safe operation cannot be established, do not install or use this project. Restore the original configuration if faults or unexpected behavior occur.

See also [hardware documentation](docs/HARDWARE.md) and the [MIT License](LICENSE).
