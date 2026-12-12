/*        GPIO'4'Cars - add-on board for Odroid N2+
|                          ZYSSAi
|
|  ATtiny204 (3.3 V from MCP1703) - megaTinyCore
|
|  ARDUINO IDE SETTINGS (Tools menu)
|    - Board ........................ ATtiny1604/804/404/204 (no Optiboot)
|    - Chip ......................... ATtiny204
|    - Clock ........................ 5 MHz internal
|    - millis()/micros() timer ...... TCB0
|    - BOD voltage level ............ 2.6 V
|    - BOD mode active/sleeping ..... Enabled hold wakeup/Disabled
|    - UPDI/Reset pin function ...... UPDI
|    After changing clock or BOD: "Burn Bootloader" to write the fuses
|
|                            +-\/-+
|                      VCC  1|O   |14  GND
|    NC           PA4       2|    |13  10    PA3    input_PWM
|    NC           PA5    1  3|    |12  9     PA2    input_5v
|    NC           PA6    2  4|    |11  8     PA1    RESET  (software)
|    ACC          PA7    3  5|    |10        PA0    UPDI
|    NC           PB3    4  6|    |9   7     PB0    PRES (12V)
|    output_PWM   PB2    5  7|    |8   6     PB1    output_Power
|                            +----+
|
|  BEHAVIOUR
|    - 12V comes on ..................... N2 starts
|    - ACC off, N2 still running ........ power cut after 5 min
|    - ACC off, N2 halted ............... power cut (after the 60 s boot time)
|    - 12V off, ACC on (abnormal) ....... power cut after 5 min
|    - 12V and ACC off .................. immediate power cut
|    - ACC comes back, 12V on ........... power on again
|    - RESET pulled to ground ........... 3 s power cut, then restart
*/

#include <avr/sleep.h>

// ======================= PINS ======================
const uint8_t PIN_INPUT_5V      = 9;    // N2 GPIO: high = N2 running
const uint8_t PIN_INPUT_12V     = 7;    // PRES, active low (Q1)
const uint8_t PIN_INPUT_ACC     = 3;    // accessories, active low (Q2)
const uint8_t PIN_INPUT_PWM     = 10;   // brightness request from the N2
const uint8_t PIN_OUTPUT_PWM    = 5;    // PB2 = WO2 output of timer TCA0
const uint8_t PIN_OUTPUT_POWER  = 6;    // N2 power supply
const uint8_t PIN_INPUT_RESET   = 8;    // software reset, active low

// ===================== SETTINGS ====================
const int      THRESHOLD_5V   = 615;      // out of 1023, about 1.98 V
const uint32_t ACC_HOLD_TIME  = 300000;   // ms: 5 min after ACC goes off
const uint32_t BOOT_TIME      = 60000;    // ms: time given to the N2 to boot
const uint32_t RESTART_DELAY  = 0;        // ms added to the 3 s in powerOff()

// ====================== STATES =====================
enum : uint8_t {
  STATE_OFF,          // N2 not powered, waiting for 12V or ACC
  STATE_ON,           // N2 powered
  STATE_RESTARTING    // power cut in progress before powering again
};

// ===================== VARIABLES ===================
uint8_t state = STATE_OFF;

// Timestamps (ms, from millis())
uint32_t powerOnTime  = 0;    // last time the N2 was powered
uint32_t restartTime  = 0;    // start of the power cut during a restart
uint32_t lastBothTime = 0;    // last time 12V and ACC were both present
uint32_t t12v = 0, tAcc = 0, t5v = 0;    // last detection of each signal

// Filtered signals: true = present
bool ignition  = false;    // 12V
bool acc       = false;    // accessories
bool n2Running = false;    // N2 GPIO

// Values from the previous loop, to detect a signal coming on
bool previousIgnition = false;
bool previousAcc      = false;

bool booting = false;      // true = the N2 is booting, low brightness

// ===================== FUNCTIONS ===================

// Glitch filter: the signal becomes true immediately,
// but only goes back to false after "holdTime" ms of absence.
// The subtraction millis() - t stays correct when millis() overflows.
void filterSignal(bool raw, bool &value, uint32_t &t, uint32_t holdTime) {
  if (raw) { value = true; t = millis(); }
  else if (millis() - t >= holdTime) value = false;
}

// Powers the N2 and enables the PWM
void powerOn() {
  booting = true;
  TCA0.SINGLE.CMP2 = 5;                  // low brightness (5/250)
  digitalWrite(PIN_OUTPUT_POWER, HIGH);
  pinMode(PIN_OUTPUT_PWM, OUTPUT);
  powerOnTime = lastBothTime = millis(); // restart the timers
  state = STATE_ON;
}

// Cuts the N2 power
void powerOff() {
  digitalWrite(PIN_OUTPUT_POWER, LOW);
  pinMode(PIN_OUTPUT_PWM, INPUT);        // pin as input = PWM disabled
  state = STATE_OFF;
  delay(3000);                           // minimum off time before powering again
}

// Cuts the power, then powers the N2 again (see STATE_RESTARTING)
void restart() {
  powerOff();
  restartTime = millis();
  state = STATE_RESTARTING;
}

// ===================== LOW POWER ===================

// Pin change interrupts: only used to wake up, just clear the flags
ISR(PORTA_PORT_vect) { PORTA.INTFLAGS = PORTA.INTFLAGS; }
ISR(PORTB_PORT_vect) { PORTB.INTFLAGS = PORTB.INTFLAGS; }

// Power-down sleep until 12V (PB0) or ACC (PA7) changes
void sleepUntilChange() {
  ADC0.CTRLA &= ~ADC_ENABLE_bm;                  // ADC off
  PORTA.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;    // RESET: pull-up off
  PORTA.PIN2CTRL = PORT_ISC_INPUT_DISABLE_gc;    // 5V sense
  PORTA.PIN3CTRL = PORT_ISC_INPUT_DISABLE_gc;    // PWM input
  PORTB.PIN2CTRL = PORT_ISC_INPUT_DISABLE_gc;    // PWM output (floating)

  cli();                                         // no edge can be missed below
  PORTB.PIN0CTRL = PORT_ISC_BOTHEDGES_gc;        // 12V wakes up
  PORTA.PIN7CTRL = PORT_ISC_BOTHEDGES_gc;        // ACC wakes up
  // Sleep only if the inputs still match what the program knows
  if (ignition == !digitalRead(PIN_INPUT_12V) && acc == !digitalRead(PIN_INPUT_ACC)) {
    sleep_enable();
    sei();
    sleep_cpu();                                 // wakes up here
    sleep_disable();
  }
  sei();

  PORTB.PIN0CTRL = 0;
  PORTA.PIN7CTRL = 0;
  PORTB.PIN2CTRL = 0;
  PORTA.PIN3CTRL = 0;
  PORTA.PIN2CTRL = 0;
  PORTA.PIN1CTRL = PORT_PULLUPEN_bm;             // RESET pull-up back on
  ADC0.CTRLA |= ADC_ENABLE_bm;
}

// ======================= SETUP =====================
void setup() {
  pinMode(PIN_INPUT_5V, INPUT);
  pinMode(PIN_INPUT_12V, INPUT);
  pinMode(PIN_INPUT_ACC, INPUT);
  pinMode(PIN_INPUT_PWM, INPUT);
  pinMode(PIN_INPUT_RESET, INPUT_PULLUP);
  pinMode(PIN_OUTPUT_POWER, OUTPUT);
  powerOff();                            // everything is off at start

  // Unused pins: input buffer off to avoid leakage
  PORTA.PIN4CTRL = PORT_ISC_INPUT_DISABLE_gc;
  PORTA.PIN5CTRL = PORT_ISC_INPUT_DISABLE_gc;
  PORTA.PIN6CTRL = PORT_ISC_INPUT_DISABLE_gc;
  PORTB.PIN3CTRL = PORT_ISC_INPUT_DISABLE_gc;
  set_sleep_mode(SLEEP_MODE_PWR_DOWN);

  // 20 kHz PWM on TCA0: 5 MHz / (249 + 1)
  takeOverTCA0();                        // take TCA0 back from megaTinyCore
  TCA0.SINGLE.CTRLB = TCA_SINGLE_CMP2EN_bm | TCA_SINGLE_WGMODE_SINGLESLOPE_gc;
  TCA0.SINGLE.PER   = 249;
  TCA0.SINGLE.CTRLA = TCA_SINGLE_CLKSEL_DIV1_gc | TCA_SINGLE_ENABLE_bm;
}

// ===================== MAIN LOOP ===================
void loop() {
  // 1. Read the inputs
  // "!" inverts 12V and ACC: because of Q1 and Q2,
  // the pin is high when the signal is absent.
  filterSignal(!digitalRead(PIN_INPUT_12V), ignition, t12v, 1000);
  filterSignal(!digitalRead(PIN_INPUT_ACC), acc,      tAcc, 1000);
  filterSignal(analogRead(PIN_INPUT_5V) > THRESHOLD_5V, n2Running, t5v, 1000);

  // Power-on request: 12V comes on, or ACC comes back while 12V is present
  bool powerRequest = (ignition && !previousIgnition) || (ignition && acc && !previousAcc);
  // True once the N2 has had time to boot
  bool bootTimeOver = millis() - powerOnTime >= BOOT_TIME;

  // 2. Software reset ("!" because the pin has a pull-up)
  if (!digitalRead(PIN_INPUT_RESET) && state == STATE_ON) restart();

  // 3. Power management
  switch (state) {
    case STATE_OFF:
      if (powerRequest) powerOn();
      break;

    case STATE_ON:
      // The 5 min timer only reloads when 12V and ACC are both present
      if (ignition && acc) lastBothTime = millis();

      if (!ignition && !acc) powerOff();                                // all off
      else if (millis() - lastBothTime >= ACC_HOLD_TIME) powerOff();    // 5 min elapsed
      else if (ignition && !acc && !n2Running && bootTimeOver) powerOff();  // N2 halted
      break;

    case STATE_RESTARTING:
      if (!ignition && !acc) state = STATE_OFF;                         // give up
      else if (millis() - restartTime >= RESTART_DELAY) powerOn();
      break;
  }

  // 4. Brightness
  if (state == STATE_ON) {
    int pwmIn = analogRead(PIN_INPUT_PWM);       // 0 to 1023
    if (!booting) {
      // Copy the request (pwmIn x 3/16), 191/250 maximum (76 %)
      TCA0.SINGLE.CMP2BUF = (pwmIn >> 4) + (pwmIn >> 3) + 1;
    }
    else if (millis() - powerOnTime >= 1000 && pwmIn >= 250 && pwmIn <= 400) {
      booting = false;                           // the N2 signals the end of boot
    }
  }

  // 5. Save values for the next loop
  previousIgnition = ignition;
  previousAcc = acc;

  // 6. Sleep while the N2 is off, otherwise wait for the next loop
  if (state == STATE_OFF) sleepUntilChange();
  delay(20);
}