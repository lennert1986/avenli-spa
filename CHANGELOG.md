# Changelog

## 1.9.13-RMT — 2026-12-28 (experimental interrupt hardening)

- Replace polling `rmt_tx_wait_all_done` with an atomic RMT completion callback and retain the independent TX deadline and physical echo validation.
- Detect sustained rapid GPIO IRQs before mirroring or readback. Mask both bus IRQs, release outputs, discard partial data and disable HA control until restart; restore passive bridging only after sampled idle. Report `IRQGUARD` counters and invalidate previous feedback.
- Allocate Avenli RMT before ordinary hardware components; register its fixed one-block allocation with the recent ESPHome resource validator and specify 48 LED symbols in the S3 example.
- Host regression for rapid edge gate. Physical validation required; exact interrupt-watchdog root cause remains unconfirmed.

## 1.9.12-RMT — 2026-12-28 (experimental initialization diagnostics)

- Persist exact RMT initialization stage, ESP error, GPIO matrix signal and pad input/open-drain state in periodic logs and denied HA-control requests.
- Separate detection of the allocated RMT matrix route from explicit GPIO pad configuration. Verify both the passive pad and routed open-drain input state before enabling control. Failed setup retains the original native bridge.
- Host/compile checks do not prove physical timing or actual cause of a field initialization failure.

## 1.9.11-RMT — 2026-12-28 (experimental hardware TX branch)

- Replace chained per-pulse software timer callbacks with an ESP-IDF RMT hardware transaction containing all 33 symbols. The open-drain pin is inverted so hardware idle/EOT zero releases the bus.
- Monitor actual GPIO readback for expected edges and widths; refuse to count a mismatching waveform as a completed send. Detach RMT before fallback; a TX fault disables this experimental sender until restart.
- Preserve original GPIO pass-through outside finite TX transactions. Failure to allocate or initialize RMT leaves HA control unavailable, not the native bridge.
- Add host waveform/readback tests. Compilation does not verify physical pad routing, clock stability, or collisions; test on an isolated bench before connected use. Main remains V1.9.10 until validation.

## 1.9.10 — 2026-12-28 (TX watchdog lock contention)

- Fix a V1.9.9 race: normal decoder watchdog polls no longer take the TX guard; atomic timestamp snapshots gate recovery, with a second check under ownership.
- Report early/late callback offset, failed step, ESP timer arm error and peak callback timing deviation. Keep original timing acceptance and failback limits; report the last ESP-IDF reset reason after reconnect.
- Field log shows two callback-busy events coincident with two TX timeouts and one additional timing failure; exact cause of the latter and a separate restart remain unverified.

## 1.9.9 — 2026-12-28 (communication hardening)

- Validate complete header and data timing, edge sequence and checksum; abandon incomplete/overflowed frames and resynchronize. Bound edge processing and preserve captured RX timestamps.
- Add sender progress/frame deadlines and pulse timing validation, release TX on failure and recover native pass-through.
- Require fresh panel/mainboard feedback for HA control; invalidate stale measured temperature, panel setpoint and equipment status rather than retaining stale positive indications.
- Add bus health diagnostics and host decoder/deadline regression tests, including timestamp wraparound.
- Original mainboard alarms and native pass-through remain unchanged. CPU0 watchdog root cause and physical timing remain unverified.

## 1.9.8 — 2026-12-28 (production-oriented cleanup)

- Remove experimental connected-panel alarm generation, its timer/ISR additions, gate, YAML option and test-specific API from the firmware.
- Remove temporary isolated bench firmware, its research instructions and UI test controls from the current branch; prior versions remain available in Git history.
- Keep the verified alternate E1–E7 mainboard decoder, passive fault/temperature/status diagnostics, automatic protocol selection and original control/bridge logic.
- Simplify ESPHome examples: no research buttons or raw per-byte sensor list by default; optional passive diagnostics remain supported.
- Retain automated protocol tests for all 256 byte values, expiry, checksums and variant detection. Full build/hardware validation not repeated.

## 1.9.7 — 2026-12-28 (E1–E7 display labels verified)

- User confirmed that synthetic raw bytes 1–7 display E1–E7 on the tested alternate panel.
- Passive mainboard fault-code sensor now decodes all seven verified display labels on the alternate profile.
- Stale or mismatching C/F data, untested values and other profiles remain explicitly unknown.
- Docs and host tests cover all 256 byte values; physical fault trigger conditions beyond the captured real E6 have not been tested.
- Optional live test remains disabled by default; remove or disable it after testing.

## 1.9.6 — 2026-12-28 (experimental connected-panel test)

- Opt-in manual single-frame panel-only alarm test for alternate model, bytes 1–7.
- Starts only with both genuine idle C/F frames, valid idle panel commands, and measured quiet timing. Never modifies genuine mainboard telegrams; aborts on unexpected edges.
- Test report is separate from mainboard fault sensors. No automatic retries or normal-code injection.
- Host gate tests only; full ESPHome compilation and hardware validation outstanding.

## 1.9.5 — 2026-12-28 (E6 confirmed on alternate unit)

- Physical panel correlation confirms alternate-model byte 2 = 0x06 → E6; 0x00 observed after fault cleared.
- New optional passive raw and fault-code sensors; unverified values and stale data remain unknown.
- Document manufacturer-manual codes separately from candidate bytes and other model variants.
- Separate experimental isolated-display test firmware and offline frame tests; no injection in the production bridge.

## 1.9.4 — 2026-12-28 (passive mainboard fault research)

- Optional raw mainboard C/F telegram text sensors and an explicitly unverified fault candidate.
- Observe original checksum-valid mainboard frames independently of status parsing; expire missing data after five seconds.
- Log nonzero byte 2 transitions at INFO. Matching 0x06 is only a candidate for E6, not a confirmed mapping or safety signal.
- No changes to the bridge, command transmission or heater control; hardware validation still required.

## 1.9.3 — 2026-12-28 (automatic protocol detection)

- Default `protocol_variant: auto`: identify legacy or alternate from three consecutive checksum-valid plausible panel frames; lock until reboot.
- HA control is refused before detection; manual profiles remain available.
- Alternate Celsius/Fahrenheit observations match the legacy unit bit; hardware command/status mapping and watchdog root cause remain pending validation.

## 1.9.2 — 2026-12-28 (experimental alternate protocol)

- Explicit `protocol_variant: legacy` (default) or `alternate` for the newly observed panel with byte 2 = 0x00.
- Alternate mainboard no longer filters on byte 2; Celsius temperature and status byte 1 interpretation remain provisional on this model.
- Optional raw RX byte diagnostics for panel, mainboard C and mainboard F frames.
- Preserve unknown bits and byte 2 when patching; existing checksum, setpoint limits and fallback retained.
- Alternate hardware control, C/F encoding and watchdog behavior still require supervised field testing.

## 1.9.1 — 2026-12-13 (field-tested source archive)

- Converts control-panel Fahrenheit setpoint frames to Celsius and back.
- Maintains bidirectional control-panel/mainboard communication.
- Home Assistant setpoint and bubbles, pump and heater controls.
- Passive mode on startup; protective fallback on communication faults.

## 1.9

- Store-and-forward command patching from Home Assistant.
- Timing and collision instrumentation, manual log marker, fallback behavior.

## 1.8.1

- Reads water temperature from Celsius-designated mainboard frames.

## 1.8

- Decoder based on LOW pulse duration.

## 1.7

- Transparent pass-through with preliminary high-pulse decoder.

The initial public repository documentation was published separately from the V1.9.1 source to allow credential sanitization.
