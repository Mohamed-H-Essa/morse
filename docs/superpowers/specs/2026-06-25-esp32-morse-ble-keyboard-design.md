# ESP32 Morse Keyer — BLE Keyboard Output — Design

**Date:** 2026-06-25
**Builds on:** `2026-06-25-esp32-morse-keyer-design.md` (the working serial keyer)
**Target:** classic ESP32 (CP2102 UART bridge), Arduino framework

## Goal

Make the existing single-lever morse keyer type decoded characters into a
laptop as a real **Bluetooth (BLE HID) keyboard**, so it can be used in any
application (editor, browser) instead of only printing to the serial monitor.

## Why BLE (not USB HID)

The board is a classic ESP32 whose USB port goes through a **CP2102
USB-to-UART bridge** (VID:PID 10C4:EA60). The original ESP32 has no native USB
device peripheral, so it cannot enumerate as a wired USB keyboard. BLE HID is
the native, no-extra-hardware path and works on this exact board.

## What stays the same

The keyer engine is unchanged: grounded-ruler paddle on GPIO32 (dot) / GPIO33
(dash), active buzzer on GPIO13, onboard LED on GPIO2, 20 WPM PARIS timing,
debounce, auto dit/dash repeat while held, letter/word gap detection.

## What changes

### 1. BLE HID keyboard layer
- Library: `ESP32-BLE-Keyboard` (T-vK), added via `platformio.ini` `lib_deps`.
- On boot the ESP32 advertises as a BLE keyboard named **"Morse Keyer"**.
- Paired once from the laptop's Bluetooth settings; auto-reconnects after.

### 2. Output: BLE only, no serial in the hot path
- Decoded characters are sent as keystrokes via `bleKeyboard`, NOT printed.
- Per-character `Serial.print` is removed (it adds latency to the keying loop).
- A single optional boot banner remains behind `#define DEBUG_SERIAL 0`
  (default off). When off, `Serial` is never used at runtime.

### 3. Character dispatch (`typeChar`)
At the letter gap, the buffered dit/dah pattern is resolved, then dispatched:
- **Enter** — pattern `.-.-.` (prosign **AR**) → `KEY_RETURN`.
- **Backspace** — pattern `........` (8 dits, prosign **HH** / error signal)
  → `KEY_BACKSPACE`.
- Otherwise → normal table lookup → `bleKeyboard.write(ch)`.
- Unknown patterns are ignored (nothing typed), not sent as `?`.

The two control patterns are intercepted BEFORE the normal table lookup.

### 4. Decode table change
`.-.-.` currently maps to `+`. Since Enter reuses `.-.-.`, the `+` entry is
**removed** from the table. `........` maps to nothing today, so Backspace is a
free addition. No other table entry overlaps these two patterns, so neither
control key can be produced by a normal letter, number, or kept punctuation.

### 5. Smart spacing at word gap
At the word gap, send a SPACE **only if the last emitted key was not already a
space and not Enter**. Tracked with a `lastEmittedWasGap` flag that is:
- set `true` after sending SPACE or ENTER (so a following idle word-gap does
  not pile on more spaces),
- set `false` after typing any normal character or BACKSPACE.

This implements the rule: 7-unit gap = one space, but never a run of spaces
while the operator sits idle.

### 6. Connection guard
If BLE is not connected, `typeChar` drops the character (no buffering), so a
backlog of letters is not dumped onto the laptop the moment it connects. The
onboard LED still mirrors keying regardless of connection state.

## Control-key patterns (final)

| Action     | Pattern    | Prosign | Overlap check                          |
|------------|------------|---------|----------------------------------------|
| Enter      | `.-.-.`    | AR      | Not a letter/number; `+` removed       |
| Backspace  | `........` | HH      | Not a letter/number; was unused        |

**Enter is `.-.-.`** — di-dah-di-dah-dit.

## Code structure

Single sketch, evolved from the working one:
1. Config — pins, WPM, `DEBUG_SERIAL` flag, BLE device name.
2. Timing derivation — unchanged.
3. Output helpers — buzzer + LED — unchanged.
4. Input layer — debounced contacts — unchanged.
5. Decode table — `+` removed; control patterns handled in dispatch.
6. Element engine — non-blocking state machine — unchanged.
7. **BLE output layer (new)** — `typeChar`, control-pattern interception,
   smart spacing, connection guard.
8. Decoder gaps — call `typeChar` instead of `Serial.print`.
9. `setup()` / `loop()` — init `bleKeyboard`; self-test beep stays (it does not
   type, only beeps + LED).

## Testing

- **Compile**: verified for `esp32dev` with the BLE library via PlatformIO.
- **Pairing + typing**: cannot be verified headless; the user pairs from the
  laptop Bluetooth settings and keys a few characters into a text field to
  confirm. Pairing steps provided.

## Out of scope (YAGNI)

- USB HID (impossible on this board).
- Multi-device pairing / device switching.
- Runtime-configurable WPM or remapping (compile-time constants).
- Re-adding `+`; math punctuation is not needed for typing text.
