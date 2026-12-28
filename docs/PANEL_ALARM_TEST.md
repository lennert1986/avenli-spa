# Experimental connected-panel alarm test

**Result (2026-12-28):** The user reported that the tested panel showed E1 through E7 for raw values 1 through 7. The passive decoder supports those seven labels starting in V1.9.7. Disable this experimental transmitter after testing. This result is not a full timing or reliability validation.

Prefer the [isolated display test](DISPLAY_BENCH.md). This optional prototype
uses the existing ESP32 bridge; it does not change the mainboard's alarm or
heating logic. The spa must be idle and supervised, with HA control disabled
and all independent heater/pump controls disabled. Do not test during use.
The proprietary communication timing and watchdog behavior are not fully
validated. A synthetic frame could interfere with panel communication, including delaying or dropping a coincident panel command. The experiment inhibits panel-to-mainboard forwarding only during the synthetic pulse train so synthetic pulses cannot intentionally be mirrored. Stop testing if communication
changes or any genuine alarm occurs. Do not use the test to clear an alarm.

In the existing YAML, add these fields under `avenli_bus_v4:` (reuse the
component ID if it already has one):

```yaml
  id: spa_bus
  experimental_panel_alarm_test: true
```

Add the template entities to the existing top-level lists, not duplicate
`number:` or `button:` keys:

```yaml
number:
  - platform: template
    name: "Alarmtest værdi"
    id: panel_alarm_test_value
    min_value: 1
    max_value: 7
    step: 1
    mode: box
    initial_value: 6
    optimistic: true
    restore_value: false

button:
  - platform: template
    name: "Test alarm på display"
    on_press:
      - lambda: |-
          id(spa_bus).request_panel_alarm_test(
              static_cast<int>(id(panel_alarm_test_value).state));
```

Compile and install with the spa's heating and circulation disabled; no
test is started on boot. Select 6 first because the E6 mapping is confirmed,
then press Test. Observe the actual display. Check logs for `TEST ONLY`.
A result of "sent" reports transmission, not display verification. A result of
"no eligible idle window" means nothing was injected. An interrupted attempt
does not retry automatically.

The isolated test remains necessary for values 0 or 8–255 or if the real
panel ignores an extra frame. This experiment does not deliberately block
ordinary mainboard messages to force the simulated alarm to remain on display.
It allows exactly one added frame per manual request, uses only the known
idle 0x90/0x98 status pattern, both recent C/F frames with byte2=0, verified idle
panel commands and recent measured quiet gaps. The original sensor readings
and fault code remain based only on native mainboard RX. Test TX is on the display GPIO, not the mainboard GPIO. Native mainboard-to-panel forwarding stays enabled. A competing native edge aborts the synthetic transmission; this is best-effort, not a certified timing guarantee.

Remove the configuration fields and test entities after experimentation.
This prototype has not been compiled with ESPHome or validated on hardware.
