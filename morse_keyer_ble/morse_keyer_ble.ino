/*
 * ESP32 Single-Lever Morse Keyer — BLE Keyboard Output
 * -----------------------------------------------------
 * Same grounded-ruler paddle keyer as morse_keyer.ino, but instead of printing
 * decoded characters to the serial monitor it types them into a laptop as a
 * real Bluetooth (BLE HID) keyboard. Works in any application.
 *
 * The board is a classic ESP32 (CP2102 UART bridge) with no native USB, so a
 * wired USB keyboard is impossible — BLE HID is the native path.
 *
 * Pairing:
 *   1. Flash and power the board.
 *   2. On the laptop, open Bluetooth settings and pair with "Morse Keyer".
 *   3. Focus any text field and start keying.
 *
 * Control patterns (do not overlap any letter/number):
 *   Enter      = .-.-.     (prosign AR)
 *   Backspace  = ........  (8 dits, prosign HH / error signal)
 *
 * Output:
 *   - Active buzzer on GPIO13 + onboard LED on GPIO2 mirror keying.
 *   - Decoded characters are sent over BLE only (no per-character serial).
 *
 * Wiring:
 *   Dot contact  -> GPIO32   (INPUT_PULLUP, reads LOW when touched)
 *   Dash contact -> GPIO33   (INPUT_PULLUP, reads LOW when touched)
 *   Ruler/common -> GND
 *   Buzzer (+)   -> GPIO13,  Buzzer (-) -> GND
 *   Status LED   -> GPIO2    (onboard)
 *
 * Library: t-vk/ESP32 BLE Keyboard  (add via platformio.ini lib_deps).
 */

#include <Arduino.h>
#include <BleKeyboard.h>

// Forward declarations of our own types (see note in morse_keyer.ino about the
// Arduino .ino auto-prototype hoisting).
struct Contact;
struct MorseEntry;

// ===========================================================================
// 1. Configuration
// ===========================================================================

static const uint8_t  PIN_DOT    = 32;   // Dot paddle contact  (INPUT_PULLUP)
static const uint8_t  PIN_DASH   = 33;   // Dash paddle contact (INPUT_PULLUP)
static const uint8_t  PIN_BUZZER = 13;   // Active buzzer
static const uint8_t  PIN_LED    = 2;    // Onboard status LED

static const uint16_t WPM = 20;          // Words per minute (PARIS standard)

static const bool BUZZER_ACTIVE_HIGH = true;  // Active buzzer: HIGH = sound
static const bool LED_ACTIVE_HIGH    = true;  // Onboard LED on most ESP32 devkits

static const bool SWAP_PADDLES = false;  // Set true to swap dot/dash sides in SW

static const unsigned long DEBOUNCE_MS = 5;   // Contact debounce window

// Set to 1 to enable a one-time serial boot banner for debugging. Kept OFF by
// default: there is NO per-character serial output, so the keying loop stays
// fast. When 0, Serial is never touched at runtime.
#define DEBUG_SERIAL 0
static const unsigned long SERIAL_BAUD = 115200;

// BLE device name shown in the laptop's Bluetooth list.
static const char *BLE_NAME = "Morse Keyer";

// Control patterns (intercepted before normal table lookup).
static const char *PATTERN_ENTER     = ".-.-.";     // prosign AR
static const char *PATTERN_BACKSPACE = "........";   // prosign HH (8 dits)

// ===========================================================================
// 2. Timing derivation (all derived from WPM)
// ===========================================================================

static const unsigned long UNIT_MS       = 1200UL / WPM;  // 1 dit unit
static const unsigned long DOT_MS        = 1UL * UNIT_MS;  // dot tone length
static const unsigned long DASH_MS       = 3UL * UNIT_MS;  // dash tone length
static const unsigned long ELEM_GAP_MS   = 1UL * UNIT_MS;  // gap between elements
static const unsigned long LETTER_GAP_MS = 3UL * UNIT_MS;  // gap => end of letter
static const unsigned long WORD_GAP_MS   = 7UL * UNIT_MS;  // gap => end of word

// ===========================================================================
// 3. BLE keyboard object
// ===========================================================================

BleKeyboard bleKeyboard(BLE_NAME, "DIY", 100);

// ===========================================================================
// 4. Output helpers (buzzer + LED move together)
// ===========================================================================

static void outputOn() {
  digitalWrite(PIN_BUZZER, BUZZER_ACTIVE_HIGH ? HIGH : LOW);
  digitalWrite(PIN_LED,    LED_ACTIVE_HIGH    ? HIGH : LOW);
}

static void outputOff() {
  digitalWrite(PIN_BUZZER, BUZZER_ACTIVE_HIGH ? LOW : HIGH);
  digitalWrite(PIN_LED,    LED_ACTIVE_HIGH    ? LOW : HIGH);
}

// ===========================================================================
// 5. Input layer — debounced, active-LOW read of the two contacts
// ===========================================================================

struct Contact {
  uint8_t       pin;
  bool          stable;        // debounced state: true = pressed (touching)
  bool          lastRaw;       // last raw reading (true = pressed)
  unsigned long lastChangeMs;  // when the raw reading last changed
};

static Contact dotContact;
static Contact dashContact;

static void contactInit(Contact &c, uint8_t pin) {
  c.pin          = pin;
  c.stable       = false;
  c.lastRaw      = false;
  c.lastChangeMs = 0;
}

// Update debounce state. Active-LOW: touching pulls the pin LOW => "pressed".
static void contactUpdate(Contact &c, unsigned long now) {
  bool raw = (digitalRead(c.pin) == LOW);
  if (raw != c.lastRaw) {
    c.lastRaw      = raw;
    c.lastChangeMs = now;
  }
  if ((now - c.lastChangeMs) >= DEBOUNCE_MS) {
    c.stable = raw;
  }
}

static bool dotHeld()  { return SWAP_PADDLES ? dashContact.stable : dotContact.stable; }
static bool dashHeld() { return SWAP_PADDLES ? dotContact.stable  : dashContact.stable; }

// ===========================================================================
// 6. Morse decode table  (note: '+' removed — .-.-. is now Enter)
// ===========================================================================

struct MorseEntry {
  const char *pattern;  // dits/dahs, e.g. ".-"
  char        symbol;   // decoded character
};

static const MorseEntry MORSE_TABLE[] = {
  {".-",    'A'}, {"-...",  'B'}, {"-.-.",  'C'}, {"-..",   'D'},
  {".",     'E'}, {"..-.",  'F'}, {"--.",   'G'}, {"....",  'H'},
  {"..",    'I'}, {".---",  'J'}, {"-.-",   'K'}, {".-..",  'L'},
  {"--",    'M'}, {"-.",    'N'}, {"---",   'O'}, {".--.",  'P'},
  {"--.-",  'Q'}, {".-.",   'R'}, {"...",   'S'}, {"-",     'T'},
  {"..-",   'U'}, {"...-",  'V'}, {".--",   'W'}, {"-..-",  'X'},
  {"-.--",  'Y'}, {"--..",  'Z'},
  {"-----", '0'}, {".----", '1'}, {"..---", '2'}, {"...--", '3'},
  {"....-", '4'}, {".....", '5'}, {"-....", '6'}, {"--...", '7'},
  {"---..", '8'}, {"----.", '9'},
  {".-.-.-", '.'}, {"--..--", ','}, {"..--..", '?'}, {"-..-.",  '/'},
  {"-...-",  '='}, {"-....-", '-'}, {".--.-.", '@'},
};
static const size_t MORSE_TABLE_LEN = sizeof(MORSE_TABLE) / sizeof(MORSE_TABLE[0]);

// Returns the decoded character, or 0 if the pattern is unknown.
static char decodePattern(const char *pattern) {
  for (size_t i = 0; i < MORSE_TABLE_LEN; ++i) {
    if (strcmp(MORSE_TABLE[i].pattern, pattern) == 0) {
      return MORSE_TABLE[i].symbol;
    }
  }
  return 0;  // unknown
}

// ===========================================================================
// 7. Element engine — non-blocking millis() state machine
// ===========================================================================

enum KeyerState { KS_IDLE, KS_TONE, KS_GAP };

static KeyerState     keyerState  = KS_IDLE;
static unsigned long  stateUntil  = 0;     // millis() at which the phase ends
static char           lastElement = 0;     // '.' or '-' of element being sent

static void beginElement(char element, unsigned long now) {
  lastElement = element;
  stateUntil  = now + (element == '.' ? DOT_MS : DASH_MS);
  keyerState  = KS_TONE;
  outputOn();
}

// ===========================================================================
// 8. BLE output layer — type a decoded character / control key
// ===========================================================================

// True after the last emitted key was a SPACE or ENTER, so a following idle
// word-gap does not produce a run of spaces.
static bool lastEmittedWasGap = true;  // start true: no leading space

// Send one decoded letter pattern as a keystroke. Handles control patterns and
// the connection guard. Returns nothing.
static void typePattern(const char *pattern) {
  if (!bleKeyboard.isConnected()) {
    return;  // drop input until paired/connected (no backlog dump)
  }

  if (strcmp(pattern, PATTERN_ENTER) == 0) {
    bleKeyboard.write(KEY_RETURN);
    lastEmittedWasGap = true;       // Enter counts as a separator
    return;
  }
  if (strcmp(pattern, PATTERN_BACKSPACE) == 0) {
    bleKeyboard.write(KEY_BACKSPACE);
    lastEmittedWasGap = false;
    return;
  }

  char ch = decodePattern(pattern);
  if (ch == 0) {
    return;  // unknown pattern: type nothing
  }
  bleKeyboard.write((uint8_t)ch);
  lastEmittedWasGap = false;
}

// Send a word-space, but only if the previous key was not already a separator.
static void typeWordSpace() {
  if (lastEmittedWasGap) {
    return;  // avoid a run of spaces while idle
  }
  if (bleKeyboard.isConnected()) {
    bleKeyboard.write(' ');
  }
  lastEmittedWasGap = true;
}

// ===========================================================================
// 9. Decoder — accumulates a pattern, dispatches on letter/word gaps
// ===========================================================================

static char          symbolBuf[12];         // current letter's dits/dahs
static uint8_t       symbolLen     = 0;
static unsigned long lastElemEndMs = 0;      // when the last element finished
static bool          letterPending = false;  // buffer has un-flushed elements
static bool          wordSpaceSent = true;   // suppress duplicate word spaces

static void appendElement(char element, unsigned long now) {
  if (symbolLen < sizeof(symbolBuf) - 1) {
    symbolBuf[symbolLen++] = element;
    symbolBuf[symbolLen]   = '\0';
  }
  letterPending = true;
  wordSpaceSent = false;
  lastElemEndMs = now;
}

static void flushLetter() {
  if (!letterPending || symbolLen == 0) {
    return;
  }
  typePattern(symbolBuf);

  symbolLen     = 0;
  symbolBuf[0]  = '\0';
  letterPending = false;
}

// Watch the silence after the last element to emit letter/word boundaries.
static void updateDecoderGaps(unsigned long now) {
  if (keyerState != KS_IDLE) {
    return;  // still keying — no gap to measure
  }
  unsigned long silence = now - lastElemEndMs;

  if (letterPending && silence >= LETTER_GAP_MS) {
    flushLetter();
  }
  if (!wordSpaceSent && silence >= WORD_GAP_MS) {
    typeWordSpace();
    wordSpaceSent = true;
  }
}

// ===========================================================================
// 10. Keyer tick — advance the element state machine each loop
// ===========================================================================

static void updateKeyer(unsigned long now) {
  switch (keyerState) {
    case KS_IDLE:
      if (dotHeld()) {
        beginElement('.', now);
      } else if (dashHeld()) {
        beginElement('-', now);
      }
      break;

    case KS_TONE:
      if ((long)(now - stateUntil) >= 0) {
        outputOff();
        appendElement(lastElement, now);
        stateUntil = now + ELEM_GAP_MS;
        keyerState = KS_GAP;
      }
      break;

    case KS_GAP:
      if ((long)(now - stateUntil) >= 0) {
        keyerState = KS_IDLE;
      }
      break;
  }
}

// ===========================================================================
// 11. Boot self-test — beep "OK" so operator confirms buzzer + LED
// ===========================================================================

static void playElementBlocking(char element) {
  outputOn();
  delay(element == '.' ? DOT_MS : DASH_MS);
  outputOff();
  delay(ELEM_GAP_MS);
}

static void playLetterBlocking(const char *pattern) {
  for (const char *p = pattern; *p; ++p) {
    playElementBlocking(*p);
  }
  delay(LETTER_GAP_MS - ELEM_GAP_MS);
}

static void selfTest() {
  playLetterBlocking("---");  // O
  playLetterBlocking("-.-");  // K
}

// ===========================================================================
// 12. setup() / loop()
// ===========================================================================

void setup() {
#if DEBUG_SERIAL
  Serial.begin(SERIAL_BAUD);
  delay(200);
  Serial.println(F("\n=== ESP32 Morse Keyer (BLE) ==="));
  Serial.print(F("WPM=")); Serial.print(WPM);
  Serial.print(F("  unit=")); Serial.print(UNIT_MS); Serial.println(F("ms"));
  Serial.print(F("Enter pattern    : ")); Serial.println(PATTERN_ENTER);
  Serial.print(F("Backspace pattern: ")); Serial.println(PATTERN_BACKSPACE);
  Serial.print(F("Advertising as   : ")); Serial.println(BLE_NAME);
#endif

  pinMode(PIN_DOT,  INPUT_PULLUP);
  pinMode(PIN_DASH, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED,    OUTPUT);
  outputOff();

  contactInit(dotContact,  PIN_DOT);
  contactInit(dashContact, PIN_DASH);

  bleKeyboard.begin();

  selfTest();  // confirm buzzer + LED before keying

  lastElemEndMs = millis();
}

void loop() {
  unsigned long now = millis();

  contactUpdate(dotContact,  now);
  contactUpdate(dashContact, now);

  updateKeyer(now);
  updateDecoderGaps(now);
}
