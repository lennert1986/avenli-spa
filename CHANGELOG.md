# Changelog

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
