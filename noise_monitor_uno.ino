/*
  Inn Noise Monitor - Arduino UNO (ATmega328P, 5 V)
  Functions used: Timer2 interrupt (1 ms tick), INT0 external interrupt (mute button),
                  Timer1 PWM (buzzer), ADC, EEPROM, Watchdog

  Wiring:
    MAX4466 mic   OUT -> A0, VCC -> 5V, GND -> GND
    Potentiometer wiper -> A1, ends -> 5V and GND
    Passive buzzer + -> D9 (OC1A) via 100R resistor, - -> GND
    LCD 2x16 I2C backpack: SDA -> A4, SCL -> A5, VCC -> 5V, GND -> GND
    Mute button -> D2 (INT0) and GND (internal pull-up)
  Libraries: none (Wire and EEPROM are built in)
*/
#include <Wire.h>
#include <EEPROM.h>
#include <avr/wdt.h>

// ---------- CONFIG ----------
#define PIN_MIC   A0
#define PIN_POT   A1
#define PIN_BUZZ  9      // OC1A = Timer1 PWM output
#define PIN_BTN   2      // INT0

const int      FULL_SCALE_P2P = 375;    // 10-bit ADC peak-to-peak = 100 % (lower = more sensitive)
const int      NOISE_FLOOR    = 10;     // p2p of the mic in a quiet room (read it from Serial)
const float    WARN_RATIO     = 0.70;   // warning starts at 70 % of threshold
const float    DB_AT_100      = 75.0;   // real dB (phone app) when the level reads 100 %
const uint8_t  WINDOW_SAMPLES = 50;     // 50 ticks x 1 ms = 50 ms window
const uint32_t MUTE_MS        = 30000UL;

// ---------- Built-in LCD driver (no library) for 2x16 with I2C backpack ----------
class MiniLCD {
  uint8_t addr, bl;
  void w4(uint8_t nib, uint8_t rs) {
    uint8_t d = (nib & 0xF0) | bl | rs;           // P0=RS P2=EN P3=backlight P4-7=D4-D7
    Wire.beginTransmission(addr); Wire.write(d | 0x04); Wire.endTransmission();
    delayMicroseconds(2);
    Wire.beginTransmission(addr); Wire.write(d & ~0x04); Wire.endTransmission();
    delayMicroseconds(60);
  }
  void send(uint8_t v, uint8_t rs) { w4(v & 0xF0, rs); w4((v << 4) & 0xF0, rs); }
  void cmd(uint8_t c) { send(c, 0); if (c <= 2) delay(3); }
public:
  MiniLCD(uint8_t a, uint8_t, uint8_t) : addr(a), bl(0x08) {}
  void init() {
    Wire.begin();                                 // UNO: SDA = A4, SCL = A5
    delay(100);
    w4(0x30, 0); delay(6);
    w4(0x30, 0); delay(2);
    w4(0x30, 0); delay(2);
    w4(0x20, 0); delay(2);                        // switch to 4-bit mode
    cmd(0x28); cmd(0x0C); cmd(0x06); cmd(0x01);
  }
  void backlight() { bl = 0x08; Wire.beginTransmission(addr); Wire.write(bl); Wire.endTransmission(); }
  void clear() { cmd(0x01); }
  void setCursor(uint8_t col, uint8_t row) { cmd(0x80 | (col + (row ? 0x40 : 0))); }
  void print(const char* s) { while (*s) send(*s++, 1); }
};
MiniLCD lcd(0x27, 16, 2);

// ---------- GLOBALS ----------
volatile bool     sampleFlag = false;
volatile bool     btnFlag = false;
volatile uint32_t lastBtnIsr = 0;

struct Settings { uint8_t magic; uint8_t thr; uint32_t events; } cfg;
bool     eepromDirty = false;
uint32_t lastEepromSave = 0;

int      mn = 1023, mx = 0;
int      sMin = 1023, sMax = 0;      // raw min/max over 1 s, for Serial calibration
uint8_t  nSamp = 0;
float    level = 0;                  // smoothed noise 0..100
int      threshold = 60;             // % set by pot
uint8_t  state = 0, prevState = 0;   // 0 quiet, 1 a little loud, 2 too loud
uint32_t muteUntil = 0;

// ---------- INTERRUPTS ----------
ISR(TIMER2_COMPA_vect) { sampleFlag = true; }          // fires every 1 ms

void onButton() {                                      // INT0, falling edge
  uint32_t now = millis();
  if (now - lastBtnIsr > 200) { btnFlag = true; lastBtnIsr = now; }   // debounce
}

// ---------- BUZZER (Timer1 fast PWM, mode 14, TOP = ICR1) ----------
void buzzOn(uint16_t freq, uint8_t dutyPct) {
  uint16_t top = (uint16_t)((F_CPU / 8UL) / freq - 1);  // timer clock = 2 MHz (prescaler 8)
  ICR1  = top;                                          // ICR1 sets the frequency
  OCR1A = (uint32_t)top * dutyPct / 100;                // OCR1A sets the duty (volume)
  TCNT1 = 0;
  TCCR1A |= _BV(COM1A1);                                // connect PWM to D9
}
void buzzOff() {
  TCCR1A &= ~_BV(COM1A1);                               // disconnect PWM from D9
  PORTB &= ~_BV(PB1);                                   // force pin low
}

uint32_t lastBeep = 0;
bool beeping = false;
void updateBuzzer() {
  uint32_t now = millis();
  if (now < muteUntil || state == 0) { buzzOff(); beeping = false; return; }
  // state 1: small beep (low pitch, 5 % duty) every 2 s
  // state 2: loud beep (high pitch, 50 % duty) every 300 ms
  uint32_t interval = (state == 2) ? 300 : 2000;
  uint32_t length   = (state == 2) ? 150 : 60;
  if (!beeping && now - lastBeep >= interval) {
    beeping = true; lastBeep = now;
    if (state == 2) buzzOn(3000, 50); else buzzOn(1500, 5);
  } else if (beeping && now - lastBeep >= length) {
    beeping = false; buzzOff();
  }
}

// ---------- EEPROM ----------
void loadSettings() {
  EEPROM.get(0, cfg);
  if (cfg.magic != 0xA5 || cfg.thr < 10 || cfg.thr > 100) {   // first run or corrupt
    cfg.magic = 0xA5; cfg.thr = 60; cfg.events = 0;
    EEPROM.put(0, cfg);
  }
  threshold = cfg.thr;
}
void saveSettings() {
  EEPROM.put(0, cfg);              // put() only writes bytes that changed
  eepromDirty = false;
  lastEepromSave = millis();
}

// ---------- SETUP ----------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);

  // ADC: prescaler 16 -> 1 MHz ADC clock (~16 us per read instead of ~112 us)
  ADCSRA = (ADCSRA & 0xF8) | _BV(ADPS2);

  // Timer1: fast PWM mode 14 (WGM13:0 = 1110), prescaler 8, output off for now
  TCCR1A = _BV(WGM11);
  TCCR1B = _BV(WGM13) | _BV(WGM12) | _BV(CS11);
  buzzOff();

  // Timer2: CTC mode, prescaler 64 -> 250 kHz, OCR2A = 249 -> 1 kHz (1 ms) interrupt
  noInterrupts();
  TCCR2A = _BV(WGM21);
  TCCR2B = _BV(CS22);
  OCR2A  = 249;
  TIMSK2 = _BV(OCIE2A);
  interrupts();

  attachInterrupt(digitalPinToInterrupt(PIN_BTN), onButton, FALLING);

  lcd.init(); lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("Noise Monitor");

  loadSettings();
  Serial.print(F("Saved threshold: ")); Serial.print(threshold);
  Serial.print(F("%  loud events: ")); Serial.println(cfg.events);
  delay(1500);
  lcd.clear();

  wdt_enable(WDTO_4S);             // reset the board if loop() hangs for 4 s
}

// ---------- LOOP ----------
uint32_t lastPot = 0, lastLcd = 0, lastSec = 0, thrChangedAt = 0;
int potAvg = -1;

void loop() {
  wdt_reset();                     // "I'm alive"
  uint32_t now = millis();

  // 1) sample the microphone on each 1 ms timer tick
  if (sampleFlag) {
    sampleFlag = false;
    for (uint8_t k = 0; k < 8; k++) {            // 8 quick reads catch audio peaks
      int v = analogRead(PIN_MIC);
      if (v < mn) mn = v;
      if (v > mx) mx = v;
      if (v < sMin) sMin = v;
      if (v > sMax) sMax = v;
    }
    if (++nSamp >= WINDOW_SAMPLES) {             // one 50 ms window finished
      float p2p = (float)(mx - mn) - NOISE_FLOOR;
      if (p2p < 0) p2p = 0;
      float pct = constrain(p2p * 100.0 / (FULL_SCALE_P2P - NOISE_FLOOR), 0, 100);
      level = 0.5 * level + 0.5 * pct;           // smoothing
      mn = 1023; mx = 0; nSamp = 0;

      prevState = state;
      if (level >= threshold) state = 2;
      else if (level >= threshold * WARN_RATIO) state = 1;
      else state = 0;

      if (state == 2 && prevState != 2) { cfg.events++; eepromDirty = true; }
    }
  }

  // 2) potentiometer sets the threshold (10..100 %)
  if (now - lastPot >= 100) {
    lastPot = now;
    analogRead(PIN_POT);                         // throw-away read after switching channel
    int raw = analogRead(PIN_POT);
    analogRead(PIN_MIC);                         // switch back to the mic channel
    potAvg = (potAvg < 0) ? raw : (potAvg * 7 + raw) / 8;
    int t = map(potAvg, 0, 1023, 10, 100);
    if (abs(t - threshold) >= 2) { threshold = t; thrChangedAt = now; }
    if (thrChangedAt && now - thrChangedAt > 3000) {   // knob settled -> save once
      thrChangedAt = 0;
      if (cfg.thr != threshold) { cfg.thr = threshold; eepromDirty = true; }
    }
  }

  // 3) calibration print once per second
  if (now - lastSec >= 1000) {
    lastSec = now;
    Serial.print(F("MIC min=")); Serial.print(sMin);
    Serial.print(F(" max="));    Serial.print(sMax);
    Serial.print(F(" p2p="));    Serial.print(sMax - sMin);
    Serial.print(F(" level="));  Serial.print((int)level);
    Serial.print(F("% dB~"));
    if (level >= 1) Serial.print(DB_AT_100 + 20.0 * log10(level / 100.0), 1);
    else            Serial.print(F("--"));                // too quiet to estimate
    Serial.print(F("  thr="));   Serial.print(threshold);
    Serial.print(F("% events=")); Serial.println(cfg.events);
    sMin = 1023; sMax = 0;
  }

  // 4) mute button (set by INT0)
  if (btnFlag) { btnFlag = false; muteUntil = now + MUTE_MS; }

  updateBuzzer();

  // 5) LCD
  if (now - lastLcd >= 250) {
    lastLcd = now;
    char l1[17];
    snprintf(l1, sizeof(l1), "L:%3d%% Thr:%3d%%", (int)level, threshold);
    const char* msg = state == 2 ? "TOO LOUD! QUIET!" :
                      state == 1 ? "Please be quiet " : "Quiet - OK      ";
    if (now < muteUntil && state) msg = "Muted           ";
    lcd.setCursor(0, 0); lcd.print(l1);
    lcd.setCursor(0, 1); lcd.print(msg);
  }

  // 6) EEPROM: write at most once per minute
  if (eepromDirty && now - lastEepromSave > 60000UL) saveSettings();
}
