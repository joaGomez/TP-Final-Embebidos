#include "hal/display.h"
#include "hal/board.h"
#include <stdbool.h>
#include <stdint.h>

#define MAX_STR_LEN 50
// Whitespace padding after string finishes cycling.
// For example if cycling string "12345" if we had no padding at some
// point the cycle would look like "3451", with 2 padding it would look
// like "345 ", "45  ", "5  1", "  12", " 123", "1234", etc
#define STR_PADDING 2

static const pin_t segmentPins[] = {
  PIN_SEG_A, PIN_SEG_B, PIN_SEG_C, PIN_SEG_D,
  PIN_SEG_E, PIN_SEG_F, PIN_SEG_G, PIN_SEG_DP
};

#define DISPLAY_UPDATE_RATE 2
#define DISPLAY_SLIDE_RATE 2000

static uint8_t digits[DIGITS] = {0};
static uint8_t displayString[MAX_STR_LEN + STR_PADDING] = {0};
static uint8_t displayStringLen = 0;
static uint8_t dutyPercentage = 100;

static bool digitBlink[DIGITS] = {0};
static bool blinkVisible = true;

static void updateDisplay();
static void driveDigit(uint8_t segments, uint8_t digit);
static void updateSlide();

static void initOutput(pin_t pin) {
  gpioInit(pin);
  gpioWrite(pin, LOW);
  gpioMode(pin, OUTPUT);
}

void initDisplay(void) {
  for (uint8_t i = 0; i < 8; ++i) initOutput(segmentPins[i]);
  initOutput(PIN_SEL0);
  initOutput(PIN_SEL1);
}

void displayTick(void) {
  static uint16_t updateCnt = 0;
  static uint16_t blinkCnt = 0;
  if (++blinkCnt >= 400u) {
    blinkCnt = 0;
    blinkVisible = !blinkVisible;
  }
  static uint16_t slideCnt  = 0;

  if (++updateCnt >= DISPLAY_UPDATE_RATE) {
    updateCnt = 0;
    updateDisplay();
  }
  if (++slideCnt >= DISPLAY_SLIDE_RATE) {
    slideCnt = 0;
    updateSlide();
  }
}

// TODO: replace for `increseDutyPercentage` and `decreaseDutyPercentage`.
uint8_t getDutyPercentage() {
  return dutyPercentage;
}
void setDutyPercentage(uint8_t percentage) {
  if (0 < percentage && percentage <= 100) dutyPercentage = percentage;
}

void enableDot(uint8_t digit, bool value) {
  if (value) {
    digits[digit] |= 0b10000000;
  } else {
    digits[digit] &= 0b01111111;
  }
}

bool writeSegments(uint8_t segments, uint8_t digit) {
  if (digit >= DIGITS) return false;
  digits[digit] = segments;
  return true;
}

static uint8_t char2segments[] = {
    [0] = 0b00000000,

    ['0'] = 0b00111111, ['1'] = 0b00000110, ['2'] = 0b01011011, ['3'] = 0b01001111, ['4'] = 0b01100110,
    ['5'] = 0b01101101, ['6'] = 0b01111101, ['7'] = 0b00000111, ['8'] = 0b01111111, ['9'] = 0b01101111,

    ['A'] = 0b01110111, ['B'] = 0b01111100, ['C'] = 0b00111001, ['D'] = 0b01011110, ['E'] = 0b01111001,
    ['F'] = 0b01110001, ['G'] = 0b00111101, ['H'] = 0b01110110, ['I'] = 0b00000110, ['J'] = 0b00011110,
    ['K'] = 0b01110110, ['L'] = 0b00111000, ['M'] = 0b00010101, ['N'] = 0b00110111, ['O'] = 0b00111111,
    ['P'] = 0b01110011, ['Q'] = 0b01100111, ['R'] = 0b00110001, ['S'] = 0b01101101, ['T'] = 0b01111000,
    ['U'] = 0b00111110, ['V'] = 0b00111110, ['W'] = 0b00101010, ['X'] = 0b01110110, ['Y'] = 0b01101110,
    ['Z'] = 0b01011011,

    [' '] = 0b00000000, ['-'] = 0b01000000, ['_'] = 0b00001000, ['.'] = 0b10000000,
};

bool writeCharacter(char character, uint8_t digit, bool blink) {
  if (digit >= DIGITS) return false;
  if (blink && !digitBlink[digit]) blinkVisible = true;
  digitBlink[digit] = blink;
  return writeSegments(char2segments[(uint8_t)character], digit);
}

// Writes number ands slides number if needed
void writeString(const char* string) {
  uint8_t i = 0;
  for (; i < MAX_STR_LEN && string[i] != 0; ++i) {
    displayString[i] = char2segments[(uint8_t)string[i]];
  }
  displayStringLen = i;

  for (uint8_t j = i; j < i + STR_PADDING; ++j) {
    displayString[j] = char2segments[' '];
  }

  for (uint8_t j = 0; j < DIGITS; ++j) {
    digitBlink[j] = false;
    digits[j] = displayString[j];
  }
}

void cleanDisplay() {
  for (uint8_t i = 0; i < DIGITS; ++i) {
    digits[i] = 0;
    digitBlink[i] = false;
  }
  displayStringLen = 0;
}

// Private functions

static void updateDisplay() {
  static uint8_t currentDigit = 0;
  static uint8_t duty[DIGITS] = {0};

  uint8_t xsegments = 0;
  if (digitBlink[currentDigit]) {
    xsegments = blinkVisible ? digits[currentDigit] : 0;
  } else {
    xsegments = digits[currentDigit];
  }
  // Acumular el porcentaje para que cada paso de 5 % tenga efecto.
  duty[currentDigit] += dutyPercentage;
  uint8_t segments = duty[currentDigit] >= 100u ? xsegments : 0;
  driveDigit(segments, currentDigit);
  if (duty[currentDigit] >= 100u) duty[currentDigit] -= 100u;
  currentDigit = (currentDigit + 1) % DIGITS; // cicleo por los digitos
}

static void driveDigit(uint8_t segments, uint8_t digit) {
  // El decoder siempre está habilitado. Apagar antes de conmutar SEL1:SEL0.
  for (uint8_t i = 0; i < 8; ++i) gpioWrite(segmentPins[i], LOW);
  gpioWrite(PIN_SEL0, (digit & 1u) != 0u);
  gpioWrite(PIN_SEL1, (digit & 2u) != 0u);
  for (uint8_t i = 0; i < 8; ++i) {
    if (segments & (1u << i)) gpioWrite(segmentPins[i], HIGH);
  }
}

static void updateSlide() {
  static uint8_t slideIdx = 0;

  if (displayStringLen == 0) return;
  if (displayStringLen <= DIGITS) {
    for (uint8_t i = 0; i < displayStringLen; ++i) {
      digits[i] = displayString[i];
    }
  } else {
    uint8_t lenWithPadding = displayStringLen + STR_PADDING;
    for (uint8_t i = slideIdx, j = 0; j < DIGITS; i = (i + 1) % lenWithPadding, ++j) {
      digits[j] = displayString[i];
    }

    slideIdx = (slideIdx + 1) % lenWithPadding;
  }
}
