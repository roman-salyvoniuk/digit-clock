#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>

const uint8_t PIN_SHIFT_LATCH = 8;
const uint8_t PIN_TFT_CS = 10;
const uint8_t PIN_TFT_DC = 9;
const uint8_t PIN_TFT_RST = 7;

const uint32_t SPI_CLOCK_HZ = 1000000UL;
const uint8_t LATCH_PULSE_US = 5;
const uint16_t POLL_INTERVAL_MS = 10;
const uint32_t RETRY_CLOCK_HZ = 250000UL;
const uint8_t INVALID_BCD = 255;
const uint8_t DUMMY_TX_BYTE = 0x00;

const uint8_t NIBBLE_SHIFT = 4;
const uint8_t NIBBLE_MASK = 0x0F;
const uint8_t MAX_DIGIT = 9;
const uint8_t DECIMAL_BASE = 10;
const uint8_t MAX_HOURS = 23;
const uint8_t MAX_MIN_SEC = 59;

const uint8_t TFT_ROTATION = 1;
const uint8_t HEADER_TEXT_SIZE = 1;
const uint8_t TIME_TEXT_SIZE = 3;
const uint8_t LABEL_TEXT_SIZE = 1;

const int16_t HEADER_X = 14;
const int16_t HEADER_Y = 12;
const int16_t TIME_X = 8;
const int16_t TIME_Y = 50;
const int16_t FOOTER_X = 12;
const int16_t FOOTER_Y = 104;

const uint16_t COLOR_BG = ST77XX_BLACK;
const uint16_t COLOR_HEADER = ST77XX_CYAN;
const uint16_t COLOR_TIME = ST77XX_GREEN;
const uint16_t COLOR_FOOTER = ST77XX_YELLOW;

const uint8_t TIME_BUF_LEN = 9;

Adafruit_ST7735 tft(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);

uint8_t currentHours = 0;
uint8_t currentMinutes = 0;
uint8_t currentSeconds = 0;
uint8_t lastHours = 255;
uint8_t lastMinutes = 255;
uint8_t lastSeconds = 255;
uint32_t lastPollMs = 0;

uint8_t decodeBcdByte(uint8_t rawByte, uint8_t maxValue) {
  uint8_t tens = (rawByte >> NIBBLE_SHIFT) & NIBBLE_MASK;
  uint8_t ones = rawByte & NIBBLE_MASK;
  if (tens > MAX_DIGIT || ones > MAX_DIGIT) {
    return INVALID_BCD;
  }
  uint8_t value = (tens * DECIMAL_BASE) + ones;
  if (value > maxValue) {
    return INVALID_BCD;
  }
  return value;
}

void initHardwarePins() {
  pinMode(PIN_SHIFT_LATCH, OUTPUT);
  digitalWrite(PIN_SHIFT_LATCH, HIGH);
  pinMode(PIN_TFT_CS, OUTPUT);
  digitalWrite(PIN_TFT_CS, HIGH);
}

void showMissingTime() {
  tft.setTextColor(COLOR_FOOTER, COLOR_BG);
  tft.setTextSize(TIME_TEXT_SIZE);
  tft.setCursor(TIME_X, TIME_Y);
  tft.print("--:--:--");
  lastHours = 255;
}

void initDisplay() {
  tft.initR(INITR_BLACKTAB);
  tft.setRotation(TFT_ROTATION);
  tft.fillScreen(COLOR_BG);
  tft.setTextColor(COLOR_HEADER, COLOR_BG);
  tft.setTextSize(HEADER_TEXT_SIZE);
  tft.setCursor(HEADER_X, HEADER_Y);
  tft.print("DIGITAL CLOCK 24H");
  tft.setTextColor(COLOR_FOOTER, COLOR_BG);
  tft.setTextSize(LABEL_TEXT_SIZE);
  tft.setCursor(FOOTER_X, FOOTER_Y);
  tft.print("SPI 3x 74HC165 READ");
  showMissingTime();
}

void latchShiftRegisters() {
  digitalWrite(PIN_SHIFT_LATCH, LOW);
  // Settle SCK while parallel load is active, as in clock_probe.
  SPI.transfer(DUMMY_TX_BYTE);
  delayMicroseconds(LATCH_PULSE_US);
  digitalWrite(PIN_SHIFT_LATCH, HIGH);
  delayMicroseconds(2);
}

void showSample(uint8_t h, uint8_t m, uint8_t s, bool valid) {
  char raw[9];
  snprintf(raw, sizeof(raw), "%02X:%02X:%02X", unsigned(h), unsigned(m), unsigned(s));
  Serial.print(millis());
  Serial.print(F(" RAW "));
  Serial.print(raw);
  Serial.println(valid ? F(" OK") : F(" INVALID BCD"));
}

void readClockRegisters() {
  uint32_t nowMs = millis();
  if ((nowMs - lastPollMs) < POLL_INTERVAL_MS) {
    return;
  }
  lastPollMs = nowMs;

  uint8_t rawSeconds, rawMinutes, rawHours, s, m, h;
  bool valid = false;
  digitalWrite(PIN_TFT_CS, HIGH);
  for (uint8_t attempt = 0; attempt < 3; ++attempt) {
    const uint32_t hz = attempt == 0 ? SPI_CLOCK_HZ : RETRY_CLOCK_HZ;
    SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE2));
    latchShiftRegisters();
    rawSeconds = SPI.transfer(DUMMY_TX_BYTE);
    rawMinutes = SPI.transfer(DUMMY_TX_BYTE);
    rawHours = SPI.transfer(DUMMY_TX_BYTE);
    SPI.endTransaction();
    s = decodeBcdByte(rawSeconds, MAX_MIN_SEC);
    m = decodeBcdByte(rawMinutes, MAX_MIN_SEC);
    h = decodeBcdByte(rawHours, MAX_HOURS);
    valid = s != INVALID_BCD && m != INVALID_BCD && h != INVALID_BCD;
    if (valid) break;
  }
  static uint32_t previous = 0xFFFFFFFFUL;
  static uint32_t lastErrorLog = 0;
  static uint32_t zeroSince = 0;
  static uint32_t lastGood = 0;
  const uint32_t frame = (uint32_t(rawHours) << 16) | (uint16_t(rawMinutes) << 8) | rawSeconds;
  if (previous != frame) {
    if (frame == 0) zeroSince = nowMs;
    previous = frame;
    if (valid) showSample(rawHours, rawMinutes, rawSeconds, true);
  }
  if (!valid && nowMs - lastErrorLog >= 250) {
    lastErrorLog = nowMs;
    showSample(rawHours, rawMinutes, rawSeconds, false);
  }
  // Only delay an unexpected all-zero sample. Show other valid times immediately.
  const bool midnight = lastHours == 23 && lastMinutes == 59 && lastSeconds == 59;
  if (!valid || (frame == 0 && !midnight && nowMs - zeroSince < 700)) {
    if (nowMs - lastGood >= 1500 && lastHours != 255) showMissingTime();
    return;
  }
  lastGood = nowMs;
  currentSeconds = s;
  currentMinutes = m;
  currentHours = h;
  renderTimeIfChanged();
}

void formatTimeString(char* buffer) {
  buffer[0] = '0' + (currentHours / DECIMAL_BASE);
  buffer[1] = '0' + (currentHours % DECIMAL_BASE);
  buffer[2] = ':';
  buffer[3] = '0' + (currentMinutes / DECIMAL_BASE);
  buffer[4] = '0' + (currentMinutes % DECIMAL_BASE);
  buffer[5] = ':';
  buffer[6] = '0' + (currentSeconds / DECIMAL_BASE);
  buffer[7] = '0' + (currentSeconds % DECIMAL_BASE);
  buffer[8] = '\0';
}

void renderTimeIfChanged() {
  if (currentHours == lastHours && currentMinutes == lastMinutes && currentSeconds == lastSeconds) {
    return;
  }
  const bool redrawAll = lastHours == 255;
  lastHours = currentHours;
  lastMinutes = currentMinutes;
  lastSeconds = currentSeconds;

  char timeText[TIME_BUF_LEN];
  formatTimeString(timeText);

  tft.setTextColor(COLOR_TIME, COLOR_BG);
  tft.setTextSize(TIME_TEXT_SIZE);
  static char displayed[TIME_BUF_LEN] = {};
  for (uint8_t i = 0; i < TIME_BUF_LEN - 1; ++i) {
    if (redrawAll || displayed[i] != timeText[i]) {
      // Built-in GFX font advances by six pixels per character at size 1.
      tft.setCursor(TIME_X + i * 6 * TIME_TEXT_SIZE, TIME_Y);
      tft.print(timeText[i]);
      displayed[i] = timeText[i];
    }
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println(F("BOOT"));
  initHardwarePins();
  SPI.begin();
  initDisplay();
}

void loop() {
  readClockRegisters();
}
