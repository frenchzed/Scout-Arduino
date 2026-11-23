// The motors, through a DRV8833 dual H-bridge module. Each motor has two inputs: both low coasts, one high drives
// that way, both high brakes. (An MX1508 has the same inputs, but most boards sold as MX1508 carry a TC1508A, rated
// for 7.2 V at most.)
//
// Both inputs get PWM at 20 kHz, "slow decay": forward holds IN1 high and pulses IN2, so the motor alternates between
// driving and braking, and reverse is the mirror image. Both directions behave the same, and the speed follows the
// duty. At 1 kHz (before), each pulse was long enough for the current to climb to the motor's stall current.
// The drive time is capped at MotorMaxPercent of each period, so the motors average their rated voltage.
//
// The driver's sleep pin (EEP on the module, its J1 bridge opened) has a resistor to ground, so the driver sleeps, its
// outputs off, while the ESP32 starts. initMotors() wakes it once the inputs are low. It sleeps again before a
// restart.
#include "Arduino.h"
#include "esp_system.h"

extern const int MotorLeftForward, MotorLeftReverse, MotorRightForward, MotorRightReverse, MotorSleepPin; // The sketch
extern const int MotorMaxPercent;

static const int PwmFreq = 20000; // Above hearing
static const int PwmBits = 11; // The most at 20 kHz: the 80 MHz clock gives 4000 steps per period
static const int Full = 1 << PwmBits; // A steady high: ledcWrite() turns this into always on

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

// Drives each motor from -65536 (full reverse) to 65536 (full forward), 0 coasting.
void driveMotors(int left, int right)
{
  output(MotorLeftForward, MotorLeftReverse, left);
  output(MotorRightForward, MotorRightReverse, right);
}

static void sleepMotors()
{
  driveMotors(0, 0);
  digitalWrite(MotorSleepPin, LOW);
}

void initMotors()
{
  const int pins[] = {MotorLeftForward, MotorLeftReverse, MotorRightForward, MotorRightReverse};
  for (int i = 0; i < 4; i++) {
    // LEDC channels 0 to 3, sharing one timer. See the PWM channels in the sketch.
    ledcAttachChannel(pins[i], PwmFreq, PwmBits, i);
    ledcWrite(pins[i], 0); // ledcAttachChannel() keeps the duty the channel already had
  }
  pinMode(MotorSleepPin, OUTPUT);
  digitalWrite(MotorSleepPin, HIGH); // Wakes the driver, now its inputs are low
  esp_register_shutdown_handler(sleepMotors); // Run by esp_restart(): firmware updates, Wi-Fi changes
}
