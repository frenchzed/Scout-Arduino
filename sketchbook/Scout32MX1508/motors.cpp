// The motors, through a DRV8833 dual H-bridge module. Each motor has two inputs: both low coasts, one high drives
// that way, both high brakes. (An MX1508 has the same inputs, but most boards sold as MX1508 carry a TC1508A, rated
// for 7.2 V at most.)
//
// Both inputs get PWM at 20 kHz, "slow decay": forward holds IN1 high and pulses IN2, so the motor alternates between
// driving and braking, and reverse is the mirror image. Both directions behave the same, and the speed follows the
// duty. At 1 kHz (before), each pulse was long enough for the current to climb to the motor's stall current.
// The drive time is capped at MotorMaxPercent of each period, so the motors average their rated voltage.
//
// Speed changes ramp, from stopped to full in RampMs, so starts, stops and reversals don't draw the stall current,
// nor make the battery's voltage drop. Stopping brakes the motors down to stopped, then coasts.
//
// The driver's sleep pin (EEP on the module) is optional. Wired to MotorSleepPin, with the module's J1 bridge cut and a
// resistor to ground, the driver sleeps, its outputs off, while the ESP32 starts. initMotors() wakes it once the inputs
// are low. It sleeps again before a restart. Unconnected, the pin drives nothing.
//
// A crash or a brownout restarts the ESP32 without stopping the PWM: the motor pins go low as it starts.
#include "Arduino.h"
#include "esp_attr.h"
#include "esp_brownout.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_private/periph_ctrl.h"
#include "hal/gpio_ll.h"
#include "soc/io_mux_reg.h"
#include <mutex>

extern const int MotorLeftForward, MotorLeftReverse, MotorRightForward, MotorRightReverse, MotorSleepPin; // The sketch
extern const int MotorMaxPercent;

static const int PwmFreq = 20000; // Above hearing
static const int PwmBits = 11; // The most at 20 kHz: the 80 MHz clock gives 4000 steps per period
static const int Full = 1 << PwmBits; // A steady high: ledcWrite() turns this into always on
static const int RampMs = 300;
static const int RampStepMs = 10;
static const int RampStep = 65536 * RampStepMs / RampMs;

// Sets one motor's inputs for a drive from -65536 (full reverse) to 65536 (full forward), 0 coasting.
// The two writes take effect at the start of the next period, both of them unless a period starts between the two
// calls: then one period (50 us) mixes the old and the new setting.
static void output(int forwardPin, int reversePin, int drive)
{
  if (drive == 0) { // Coasts
    ledcWrite(forwardPin, 0);
    ledcWrite(reversePin, 0);
    return;
  }
  int percent = constrain(MotorMaxPercent, 0, 100);
  int braking = Full - (int)((int64_t)abs(drive) * Full * percent / 100 / 65536); // Of each period, the rest drives
  ledcWrite(drive > 0 ? forwardPin : reversePin, Full);
  ledcWrite(drive > 0 ? reversePin : forwardPin, braking);
}

static std::mutex rampLock; // driveMotors() (web server, controllers) and the ramp's timer
static int target[2], drive[2]; // Left, right
static esp_timer_handle_t rampTimer = NULL;

static int toward(int from, int to)
{
  return from < to ? std::min(from + RampStep, to) : std::max(from - RampStep, to);
}

// One ramp step toward the target. Returns true once there. Call with rampLock held.
static bool rampStep()
{
  drive[0] = toward(drive[0], target[0]);
  drive[1] = toward(drive[1], target[1]);
  output(MotorLeftForward, MotorLeftReverse, drive[0]);
  output(MotorRightForward, MotorRightReverse, drive[1]);
  return drive[0] == target[0] && drive[1] == target[1];
}

static void rampTick(void *)
{
  std::lock_guard<std::mutex> lock(rampLock);
  if (rampStep()) esp_timer_stop(rampTimer);
}

// Drives each motor from -65536 (full reverse) to 65536 (full forward), 0 coasting, ramping to it.
void driveMotors(int left, int right)
{
  std::lock_guard<std::mutex> lock(rampLock);
  target[0] = left;
  target[1] = right;
  if (esp_timer_is_active(rampTimer)) return; // Its next step heads there
  if (!rampStep()) esp_timer_start_periodic(rampTimer, RampStepMs * 1000);
}

// At once, without the lock: esp_restart() runs it from any task, maybe one holding the lock
static void sleepMotors()
{
  esp_timer_stop(rampTimer);
  output(MotorLeftForward, MotorLeftReverse, 0);
  output(MotorRightForward, MotorRightReverse, 0);
  digitalWrite(MotorSleepPin, LOW);
}

// The motor inputs and the sleep pin, for allLow(). In internal RAM, which the crash handler can always read.
static DRAM_ATTR uint8_t lowPins[5];
static DRAM_ATTR uint32_t lowMask;

// Sets the motor inputs and the sleep pin low together, whatever drove them: their GPIO's own output, not PWM. One pin
// at a time, a motor would drive between its two pins (ledcAttachChannel() takes about 130 us per pin). Register
// writes only, from internal RAM, so it also works in the crash handler, where the flash may be unreadable.
static void IRAM_ATTR allLow()
{
  for (uint8_t pin : lowPins) {
    gpio_ll_set_level(&GPIO, pin, 0); // Its output, once enabled
    gpio_ll_matrix_out_default(&GPIO, pin); // Instead of PWM: low now if the output was on
  }
  GPIO.enable_w1ts = lowMask; // The outputs that were off, all at once. GPIO 0 to 31: the pins must be in this range
}

static void IRAM_ATTR onCrash(arduino_panic_info_t *, void *)
{
  allLow();
}

void initMotors()
{
  // At power-on, until now, the ESP32 pulls GPIO 14 and 15 up (the right motor brakes) and GPIO 12 and 13 down (the
  // left one coasts). After a crash or a brownout, the PWM may still be on: those restart the ESP32 without resetting
  // its PWM or its pins (see below).
  const int lows[] = {MotorLeftForward, MotorLeftReverse, MotorRightForward, MotorRightReverse, MotorSleepPin};
  for (int i = 0; i < 5; i++) {
    lowPins[i] = lows[i];
    lowMask |= 1UL << lows[i];
    gpio_ll_func_sel(&GPIO, lows[i], PIN_FUNC_GPIO);
  }
  allLow();
  // The PWM channels also keep their duty through those: ledcAttachChannel() would put it back on each pin, for 15 to
  // 110 us. Reset, they start at 0.
  periph_module_reset(PERIPH_LEDC_MODULE);
  // A crash or a brownout left the motors driving through the crash report and the restart, until this function,
  // 1.4 s in all (logic analyzer, after a crash). Now the pins go low as either starts.
  set_arduino_panic_handler(onCrash, NULL);
  esp_brownout_register_callback(allLow);

  const int pins[] = {MotorLeftForward, MotorLeftReverse, MotorRightForward, MotorRightReverse};
  for (int i = 0; i < 4; i++) {
    // LEDC channels 0 to 3, sharing one timer. See the PWM channels in the sketch.
    ledcAttachChannel(pins[i], PwmFreq, PwmBits, i);
    ledcWrite(pins[i], 0); // ledcAttachChannel() keeps the duty the channel already had (none, since the reset)
  }
  esp_timer_create_args_t args = {};
  args.callback = rampTick;
  args.name = "motors";
  esp_timer_create(&args, &rampTimer);
  pinMode(MotorSleepPin, OUTPUT);
  digitalWrite(MotorSleepPin, HIGH); // Wakes the driver, now its inputs are low
  esp_register_shutdown_handler(sleepMotors); // Run by esp_restart(): firmware updates, Wi-Fi changes
}
