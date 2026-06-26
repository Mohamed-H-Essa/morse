# ESP32 Morse Keyer — Dual Mode (Normal + Website) — Design

**Date:** 2026-06-26
**Builds on:** `2026-06-25-esp32-morse-ble-keyboard-design.md`
**Target:** classic ESP32 (CP2102 UART bridge), Arduino framework, BLE HID

## Goal

Add a second operating mode selected by a hardware jumper:

- **Normal mode** — current behavior: decode morse internally, type the decoded
  letters/numbers/control keys over BLE.
- **Website mode** (for http://morse.halb.it) — the paddle behaves like the two
  raw keyboard keys the site expects: left contact holds **Z**, right contact
  holds **X**. The website itself generates the dit/dah timing; the ESP32 only
  mirrors the physical contacts as held keys.

Both modes drive the onboard LED for feedback. The buzzer sounds only in Normal
mode (Website mode leaves the site to make its own sound).

## Mode selection (hardware)

The user has no spare GND or 3V3 pins, so the jumper uses two GPIOs:

- **GPIO25** — driven LOW by firmware; acts as a ground reference.
- **GPIO26** — read with `INPUT_PULLUP`.
- **Jumper GPIO25 <-> GPIO26 connected => Website mode.**
  **Jumper removed => Normal mode.**

Both pins are free, boot-safe, and pull-up capable. The mode pin is read every
loop (debounced), so the jumper can be plugged/unplugged to switch modes live
without rebooting.

## Mode A — Normal (unchanged)

Paddle -> internal 20 WPM keyer -> decode at letter gap -> type over BLE.
Enter = `.-.-.`, Backspace = `........`, smart word-spacing. Buzzer + LED mirror
keying. Identical to the currently flashed firmware.

## Mode B — Website (morse.halb.it)

- Left/dot contact (GPIO32) held -> press and HOLD `Z`; release on let-go.
- Right/dash contact (GPIO33) held -> press and HOLD `X`; release on let-go.
- The website generates all dit/dah timing; the ESP32 mirrors contacts as held
  keys, exactly like a real keyboard key being held.
- **Buzzer (GPIO13): OFF** in this mode.
- **LED (GPIO2): ON while either contact is touched** — independent pin, so it
  works without the buzzer.
- No internal decoding, no morse engine, no auto-repeat — raw hold/release only.

### Z/X mapping
Left/dot (GPIO32) = `Z`, Right/dash (GPIO33) = `X` (matches the site default).
A `SWAP_ZX` compile-time flag allows flipping without rewiring.

## Architecture

`loop()` becomes a dispatcher:

1. Update debounced contacts and the debounced mode pin (always).
2. If the mode changed since the previous loop, call `releaseAll()`:
   - lift any held Z/X keys,
   - reset the keyer state machine to IDLE and clear the decode buffer,
   - turn buzzer + LED off.
   This prevents stuck keys or half-finished elements when switching.
3. Branch on current mode:
   - **Normal:** existing `updateKeyer()` + `updateDecoderGaps()`.
   - **Website:** new `updateWebsiteMode()` — for each contact, compare its
     debounced held state against what is currently pressed over BLE; press or
     release `Z`/`X` to match. Drive LED from `(dotHeld || dashHeld)`; leave
     buzzer off.

Both modes share the same debounced `Contact` inputs and the same
`bleKeyboard` object, keeping each path small and independently readable.

## Pin map (final)

| Signal              | Pin    | Mode notes                                  |
|---------------------|--------|---------------------------------------------|
| Dot/left contact    | GPIO32 | INPUT_PULLUP; Normal=dot, Website=Z         |
| Dash/right contact  | GPIO33 | INPUT_PULLUP; Normal=dash, Website=X        |
| Buzzer (+)          | GPIO13 | On in Normal; OFF in Website                |
| Status LED          | GPIO2  | Mirrors keying (Normal) / contact (Website) |
| Mode ground ref     | GPIO25 | Driven LOW by firmware                      |
| Mode read           | GPIO26 | INPUT_PULLUP; LOW (jumpered) => Website      |
| Ruler / common      | GND    |                                             |

## Edge cases

- **Switch mid-press:** `releaseAll()` lifts stuck keys and resets state.
- **Both contacts active (Website):** press both Z and X (mirrors hardware; the
  ruler normally only touches one).
- **BLE disconnected:** no key events sent in either mode (connection guard);
  LED still mirrors input.
- **Mode-pin bounce:** the mode pin is debounced like the paddle contacts.

## Testing

- **Compile:** verified for `esp32dev` with the BLE library via PlatformIO.
- **Behavior:** user pairs over BLE, then:
  - No jumper -> Normal mode types decoded letters (already verified path).
  - Jumper 25<->26 -> Website mode: on morse.halb.it, holding left = Z held,
    right = X held; site generates the morse. LED follows; buzzer silent.

## Out of scope (YAGNI)

- Runtime-configurable Z/X keys or WPM (compile-time constants).
- A third mode or on-screen mode indicator beyond the LED behavior.
- Verifying the site's exact key handling beforehand (user opted to proceed).
