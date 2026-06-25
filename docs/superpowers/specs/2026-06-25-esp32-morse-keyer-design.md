# ESP32 Single-Lever Morse Keyer — Design

**Date:** 2026-06-25
**Target:** ESP32 (Arduino framework), ~20 WPM CW keyer

## Goal

Read a single-lever "grounded ruler" paddle on two GPIOs, generate Morse code
elements automatically (dot side / dash side), drive an active buzzer + onboard
LED as a sidetone/indicator, and decode the keyed Morse to readable text on the
serial monitor.

## Hardware

The paddle is NOT a conventional dual-lever iambic keyer. A grounded ruler
(common = GND) touches one of two fixed contacts at a time:

- Touching the **dot** contact pulls one input LOW.
- Touching the **dash** contact pulls the other input LOW.
- The two are mutually exclusive — the ruler cannot touch both, so true iambic
  "squeeze" is physically impossible. We therefore implement a single-lever
  auto keyer, not an iambic A/B keyer.

### Wiring (final)

| Signal        | Pin     | Mode / Notes                                   |
|---------------|---------|------------------------------------------------|
| Dot contact   | GPIO32  | `INPUT_PULLUP`; LOW when ruler touches it      |
| Dash contact  | GPIO33  | `INPUT_PULLUP`; LOW when touched               |
| Common (ruler)| GND     | The ruler is tied to ground                    |
| Buzzer (+)    | GPIO13  | Active buzzer: HIGH = sound, LOW = silent      |
| Buzzer (−)    | GND     |                                                |
| Status LED    | GPIO2   | Onboard LED; mirrors the buzzer                |

Inputs moved off GPIO34/35 (input-only, no internal pull-ups) to GPIO32/33,
which support `INPUT_PULLUP` — no external resistors required. Active-LOW logic.

## Timing (PARIS standard, 20 WPM)

One dit-unit = `1200 / WPM` ms. At 20 WPM that is **60 ms**.

| Element / gap        | Duration   | At 20 WPM |
|----------------------|------------|-----------|
| Dot (tone)           | 1 unit     | 60 ms     |
| Dash (tone)          | 3 units    | 180 ms    |
| Inter-element gap    | 1 unit     | 60 ms     |
| Letter gap           | 3 units    | 180 ms    |
| Word gap             | 7 units    | 420 ms    |

All durations derive from a single `WPM` constant; changing it rescales
everything.

## Behavior — auto dot/dash keyer

- Hold the **dot** side → repeating dits (60 ms tone, 60 ms gap) while held.
- Hold the **dash** side → repeating dahs (180 ms tone, 60 ms gap) while held.
- If a side is released mid-gap, the current element completes cleanly and no
  new element starts.
- Each completed element drives buzzer + LED for its tone duration and appends
  `.` or `-` to the current symbol buffer.
- Inputs are debounced (~5 ms) so contact bounce cannot inject spurious
  elements.

## Decoding

- A lookup table maps dit/dah patterns to characters: A–Z, 0–9, and common
  punctuation (`. , ? / = + - @`), plus prosign-friendly handling where trivial.
- After a **letter gap** of silence with a non-empty buffer → decode the buffer,
  print the character, clear the buffer.
- After a **word gap** of silence → print a single space (once per word).
- Unknown patterns print `?`.

## Serial output

At 115200 baud:

- **Boot banner** with WPM, unit ms, and gap thresholds (timing debug).
- **Raw elements**: `.` / `-` printed as each element completes.
- **Decoded text**: the resolved character printed at the letter gap; space at
  the word gap. Raw and decoded streams are visually distinguishable (raw shown
  inline; decoded shown with a `=>` marker per letter).

## Self-test

On boot, after the banner, the keyer auto-sends the prosign-free word **"OK"**
(`--- -.-`) on buzzer + LED so the operator confirms output hardware works
before keying. The decoder is bypassed during self-test (it is generated, not
keyed).

## Code structure (single `.ino`)

1. **Config** — pins, `WPM`, buzzer active level, debounce ms, `SWAP_PADDLES`
   flag to flip dot/dash sides in software.
2. **Timing derivation** — compute unit/element/gap ms from `WPM` at startup.
3. **Input layer** — debounced active-LOW read of both contacts.
4. **Element engine** — non-blocking `millis()` state machine:
   IDLE → TONE → GAP, selecting dot/dash by which side is held; drives
   buzzer + LED.
5. **Decoder** — accumulates pattern, watches letter/word gaps via `millis()`,
   looks up and prints characters.
6. **`setup()` / `loop()`** — non-blocking wiring; `loop()` never calls
   `delay()` during keying so input stays responsive.

### Key design choice

`millis()`-based state machines instead of `delay()`. This keeps the keyer
responsive: it detects paddle release mid-element and times gaps accurately —
which a `delay()`-based loop cannot do cleanly.

## Out of scope (YAGNI)

- Iambic A/B modes (physically impossible with this paddle).
- Adjustable speed at runtime (single `WPM` constant; recompile to change).
- Persisting decoded text to flash / sending over WiFi.
