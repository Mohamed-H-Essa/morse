/*
 * ESP32 Single-Lever Morse Keyer
 * --------------------------------
 * A "grounded ruler" paddle: the ruler is tied to GND (common) and touches one
 * of two fixed contacts at a time. Touching the DOT contact sends repeating
 * dits; touching the DASH contact sends repeating dahs. The two are mutually
 * exclusive (no iambic squeeze possible), so this is a single-lever auto keyer.
 *
 * Output:
 *   - Active buzzer on GPIO13 (HIGH = sound).
 *   - Onboard LED on GPIO2 mirrors the buzzer.
 *   - Serial monitor (115200) shows raw '.'/'-' and decoded letters/words.
 *
 * Timing follows the PARIS standard: unit = 1200 / WPM milliseconds.
 *
 * Wiring:
 *   Dot contact  -> GPIO32   (INPUT_PULLUP, reads LOW when touched)
 *   Dash contact -> GPIO33   (INPUT_PULLUP, reads LOW when touched)
 *   Ruler/common -> GND
 *   Buzzer (+)   -> GPIO13,  Buzzer (-) -> GND
 *   Status LED   -> GPIO2    (onboard)
 */

#include <Arduino.h>

// Forward declarations of our own types. The Arduino .ino preprocessor hoists
// auto-generated function prototypes to just after the #includes; declaring
// these structs here ensures those prototypes (which reference them) compile.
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
static const unsigned long SERIAL_BAUD = 115200;

// ===========================================================================
// 2. Timing derivation (all derived from WPM)
// ===========================================================================

static const unsigned long UNIT_MS      = 1200UL / WPM;  // 1 dit unit
static const unsigned long DOT_MS       = 1UL * UNIT_MS;  // dot tone length
static const unsigned long DASH_MS      = 3UL * UNIT_MS;  // dash tone length
static const unsigned long ELEM_GAP_MS  = 1UL * UNIT_MS;  // gap between elements
static const unsigned long LETTER_GAP_MS = 3UL * UNIT_MS; // gap => end of letter
static const unsigned long WORD_GAP_MS  = 7UL * UNIT_MS;  // gap => end of word

// ===========================================================================
// 3. Output helpers (buzzer + LED move together)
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
// 4. Input layer — debounced, active-LOW read of the two contacts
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

// Resolve which logical paddle is held, honoring SWAP_PADDLES.
static bool dotHeld()  { return SWAP_PADDLES ? dashContact.stable : dotContact.stable; }
static bool dashHeld() { return SWAP_PADDLES ? dotContact.stable  : dashContact.stable; }

// ===========================================================================
// 5. Morse decode table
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
  {"-...-",  '='}, {".-.-.",  '+'}, {"-....-", '-'}, {".--.-.", '@'},
};
static const size_t MORSE_TABLE_LEN = sizeof(MORSE_TABLE) / sizeof(MORSE_TABLE[0]);

static char decodePattern(const char *pattern) {
  for (size_t i = 0; i < MORSE_TABLE_LEN; ++i) {
    if (strcmp(MORSE_TABLE[i].pattern, pattern) == 0) {
      return MORSE_TABLE[i].symbol;
    }
  }
  return '?';  // unknown pattern
}

// ===========================================================================
// 6. Element engine — non-blocking millis() state machine
// ===========================================================================

enum KeyerState { KS_IDLE, KS_TONE, KS_GAP };

static KeyerState     keyerState   = KS_IDLE;
static unsigned long  stateUntil   = 0;     // millis() at which the phase ends
static char           lastElement  = 0;     // '.' or '-' of element being sent

// Called when an element's TONE phase begins. Returns nothing; sets timing.
static void beginElement(char element, unsigned long now) {
  lastElement = element;
  stateUntil  = now + (element == '.' ? DOT_MS : DASH_MS);
  keyerState  = KS_TONE;
  outputOn();
}

// ===========================================================================
// 7. Decoder — accumulates a pattern, flushes on letter/word gaps
// ===========================================================================

static char          symbolBuf[12];        // current letter's dits/dahs
static uint8_t       symbolLen   = 0;
static unsigned long lastElemEndMs = 0;     // when the last element finished
static bool          letterPending = false; // buffer has un-flushed elements
static bool          wordSpacePrinted = true; // suppress duplicate word spaces

static void appendElement(char element, unsigned long now) {
  // Raw output: show the dit/dah as it is keyed.
  Serial.print(element);

  if (symbolLen < sizeof(symbolBuf) - 1) {
    symbolBuf[symbolLen++] = element;
    symbolBuf[symbolLen]   = '\0';
  }
  letterPending     = true;
  wordSpacePrinted  = false;
  lastElemEndMs     = now;
}

static void flushLetter() {
  if (!letterPending || symbolLen == 0) {
    return;
  }
  char ch = decodePattern(symbolBuf);
  Serial.print("  => ");
  Serial.println(ch);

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
  if (!wordSpacePrinted && silence >= WORD_GAP_MS) {
    Serial.println("   [space]");
    wordSpacePrinted = true;
  }
}

// ===========================================================================
// 8. Keyer tick — advance the element state machine each loop
// ===========================================================================

static void updateKeyer(unsigned long now) {
  switch (keyerState) {
    case KS_IDLE:
      // Start a new element if a paddle is held. Dot has priority if (somehow)
      // both read pressed, which the hardware should never allow.
      if (dotHeld()) {
        beginElement('.', now);
      } else if (dashHeld()) {
        beginElement('-', now);
      }
      break;

    case KS_TONE:
      if ((long)(now - stateUntil) >= 0) {
        outputOff();
        appendElement(lastElement, now);   // record the completed element
        stateUntil = now + ELEM_GAP_MS;     // mandatory inter-element gap
        keyerState = KS_GAP;
      }
      break;

    case KS_GAP:
      if ((long)(now - stateUntil) >= 0) {
        keyerState = KS_IDLE;  // gap done; next loop may start a new element
      }
      break;
  }
}

// ===========================================================================
// 9. Boot self-test — auto-send "OK" so operator confirms buzzer + LED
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
  delay(LETTER_GAP_MS - ELEM_GAP_MS);  // top up to a full letter gap
}

static void selfTest() {
  Serial.println(F("Self-test: sending \"OK\" on buzzer + LED..."));
  playLetterBlocking("---");  // O
  playLetterBlocking("-.-");  // K
  Serial.println(F("Self-test done. Ready to key.\n"));
}

// ===========================================================================
// 10. setup() / loop()
// ===========================================================================

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);  // let USB serial settle

  pinMode(PIN_DOT,  INPUT_PULLUP);
  pinMode(PIN_DASH, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED,    OUTPUT);
  outputOff();

  contactInit(dotContact,  PIN_DOT);
  contactInit(dashContact, PIN_DASH);

  // Boot banner / timing debug.
  Serial.println(F("\n=== ESP32 Single-Lever Morse Keyer ==="));
  Serial.print(F("Speed       : ")); Serial.print(WPM);     Serial.println(F(" WPM"));
  Serial.print(F("Unit        : ")); Serial.print(UNIT_MS); Serial.println(F(" ms"));
  Serial.print(F("Dot / Dash  : ")); Serial.print(DOT_MS);  Serial.print(F(" / "));
                                      Serial.print(DASH_MS); Serial.println(F(" ms"));
  Serial.print(F("Letter gap  : ")); Serial.print(LETTER_GAP_MS); Serial.println(F(" ms"));
  Serial.print(F("Word gap    : ")); Serial.print(WORD_GAP_MS);   Serial.println(F(" ms"));
  Serial.print(F("Dot pin     : GPIO")); Serial.println(SWAP_PADDLES ? PIN_DASH : PIN_DOT);
  Serial.print(F("Dash pin    : GPIO")); Serial.println(SWAP_PADDLES ? PIN_DOT  : PIN_DASH);
  Serial.println();

  selfTest();

  lastElemEndMs = millis();
}

void loop() {
  unsigned long now = millis();

  contactUpdate(dotContact,  now);
  contactUpdate(dashContact, now);

  updateKeyer(now);
  updateDecoderGaps(now);
}
