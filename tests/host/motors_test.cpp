// Host tests for motors.cpp: the DRV8833's inputs and sleep pin, built with g++ against the stubs in stubs/.
// Run them with tests/host/run.sh, which builds them with motors.cpp.
#include <vector>
#include "Arduino.h"
#include "esp_system.h"
int checks=0, fails=0;
#define CHECK(c) do{checks++; if(!(c)){fails++; printf("FAIL line %d: %s\n",__LINE__,#c);}}while(0)

extern const int MotorLeftForward=12, MotorLeftReverse=13, MotorRightForward=15, MotorRightReverse=14, MotorSleepPin=2, MotorMaxPercent=66;
void initMotors(); void driveMotors(int left, int right);

// What the pins were told, in order
std::vector<std::string> events; std::map<int,uint32_t> duty; std::map<int,int> level, mode;
struct Attach { int pin; uint32_t freq; int bits, channel; }; std::vector<Attach> attached;
bool ledcAttachChannel(uint8_t p, uint32_t f, uint8_t r, uint8_t c){ attached.push_back({p,f,r,c}); duty[p]=777; return true; } // 777: a duty kept from before a restart
void ledcWrite(int p, uint32_t d){ duty[p]=d; events.push_back("pwm "+std::to_string(p)+"="+std::to_string(d)); }
void digitalWrite(int p, int v){ level[p]=v; events.push_back("pin "+std::to_string(p)+"="+std::to_string(v)); }
void pinMode(int p, int m){ mode[p]=m; }
shutdown_handler_t shutdownHandler=nullptr; int esp_register_shutdown_handler(shutdown_handler_t h){ shutdownHandler=h; return 0; }
// The GPIO registers: what each pin's output is set to, and when outputs are turned on
#include "hal/gpio_ll.h"
gpio_dev_t GPIO; std::map<int,int> outLevel, matrix, func;
void gpio_ll_set_level(gpio_dev_t*, uint32_t p, uint32_t v){ outLevel[p]=v; }
void gpio_ll_matrix_out_default(gpio_dev_t*, uint32_t p){ matrix[p]=1; }
void gpio_ll_func_sel(gpio_dev_t*, uint8_t p, uint32_t f){ func[p]=f; }
#include "esp_private/periph_ctrl.h"
void periph_module_reset(periph_module_t m){ events.push_back(m==PERIPH_LEDC_MODULE ? "reset ledc" : "reset ?"); }
arduino_panic_handler_t panicHandler=nullptr; void set_arduino_panic_handler(arduino_panic_handler_t h, void*){ panicHandler=h; }
#include "esp_brownout.h"
brownout_callback_t brownoutHandler=nullptr; int esp_brownout_register_callback(brownout_callback_t c){ brownoutHandler=c; return 0; }
void GpioEnableReg::operator=(uint32_t mask){ std::string e="enable"; for(int p=0;p<32;p++) if(mask>>p&1) e+=" "+std::to_string(p); events.push_back(e); }
SerialT Serial; unsigned long millis(){ return 0; }
// The ramp's timer: tick() is one period of it
#include "esp_timer.h"
void (*timerCb)(void*)=nullptr; bool timerOn=false; unsigned long long timerPeriod=0;
int esp_timer_create(const esp_timer_create_args_t*a, esp_timer_handle_t*t){ timerCb=a->callback; *t=(void*)1; return 0; }
int esp_timer_start_periodic(esp_timer_handle_t, unsigned long long us){ if(timerOn) abort(); timerOn=true; timerPeriod=us; return 0; }
int esp_timer_stop(esp_timer_handle_t){ timerOn=false; return 0; }
bool esp_timer_is_active(esp_timer_handle_t){ return timerOn; }
int esp_timer_start_once(esp_timer_handle_t, unsigned long long){ abort(); }

const uint32_t Full=2048;
// Each input's duty, for one motor
static bool inputs(int fwd, int rev, uint32_t f, uint32_t r){ return duty[fwd]==f && duty[rev]==r; }
// A motor's drive from its inputs, in PWM steps: + forward, - reverse, 0 coasting
static int driven(int fwd, int rev){ if(!duty[fwd] && !duty[rev]) return 0; return duty[fwd]==Full ? (int)(Full-duty[rev]) : -(int)(Full-duty[fwd]); }
static int left(){ return driven(12,13); } static int right(){ return driven(15,14); }
// Runs the ramp until it's there. Returns its steps, and checks no step is bigger than RampStep (2184 of 65536)
const int MaxStep=2184*Full*66/100/65536+1;
static int settle(){ int steps=0, l=left(), r=right(); bool smooth=true;
  while(timerOn && steps<1000){ timerCb(nullptr); steps++; if(abs(left()-l)>MaxStep || abs(right()-r)>MaxStep) smooth=false; l=left(); r=right(); }
  CHECK(smooth && !timerOn); return steps; }

int main(){
  printf("-- init\n");
  initMotors();
  CHECK(events.size()>2 && events[0]=="enable 2 12 13 14 15"); // first, the inputs and the sleep pin, in one write
  CHECK(events[1]=="reset ledc"); // then the PWM channels' duty, which survives a crash restart
  for(int p: {2,12,13,14,15}) CHECK(outLevel.count(p) && outLevel[p]==0 && matrix[p]==1 && func[p]==2); // low, plain GPIO
  CHECK(panicHandler!=nullptr && brownoutHandler!=nullptr);
  CHECK(attached.size()==4);
  const int order[]={12,13,15,14};
  for(int i=0;i<4;i++) CHECK(attached[i].pin==order[i] && attached[i].freq==20000 && attached[i].bits==11 && attached[i].channel==i);
  for(int p: order) CHECK(duty[p]==0); // not what the channel had
  CHECK(mode[2]==OUTPUT && level[2]==HIGH && events.back()=="pin 2=1"); // woken last, once the inputs are low
  CHECK(shutdownHandler!=nullptr);

  printf("-- ramping\n");
  driveMotors(65536, -65536);
  CHECK(left()>0 && left()<=MaxStep && right()<0 && right()>=-MaxStep); // a first step at once
  CHECK(timerOn && timerPeriod==10000);
  int steps=settle(); CHECK(steps==30); // and 30 more every 10 ms: 310 ms from stopped to full
  driveMotors(65536, -65536); CHECK(!timerOn); // already there
  driveMotors(-65536, 65536); timerCb(nullptr); // reversing: a step back, not a jump
  CHECK(left()>0 && left()<1351 && right()<0); steps=settle(); printf("  %d steps\n",steps);
  CHECK(steps==59 && left()==-1351 && right()==1351); // 61 in all, with the two above: 610 ms
  driveMotors(65536, 65536); timerCb(nullptr); int l=left();
  driveMotors(0, 0); // a new command while ramping only changes where it heads
  CHECK(left()==l && timerOn); settle(); CHECK(inputs(12,13,0,0) && inputs(14,15,0,0));

  printf("-- driving\n");
  // Drives 66 % of each period at most: IN2 is high (braking) the rest of it
  driveMotors(65536, -65536); settle();
  CHECK(inputs(12,13,Full,697) && inputs(14,15,Full,697)); // full forward, full reverse (right reverse is IN4, 14): 1351 of 2048, 66 %
  driveMotors(32768, -32768); settle(); // half: 33 %
  CHECK(inputs(12,13,Full,Full-675) && inputs(14,15,Full,Full-675));
  driveMotors(-16384, 16384); settle(); // a quarter, the other way round
  CHECK(inputs(13,12,Full,Full-337) && inputs(15,14,Full,Full-337));
  driveMotors(1, -1); settle(); // almost nothing: both high, braking
  CHECK(inputs(12,13,Full,Full) && inputs(14,15,Full,Full));
  driveMotors(0, 0); settle(); // coasts: both low
  CHECK(inputs(12,13,0,0) && inputs(14,15,0,0));
  CHECK(level[2]==HIGH); // stopping doesn't put the driver to sleep

  printf("-- restart\n");
  driveMotors(65536, 65536); timerCb(nullptr); events.clear(); // while ramping
  shutdownHandler();
  CHECK(inputs(12,13,0,0) && inputs(14,15,0,0) && level[2]==LOW && events.back()=="pin 2=0" && !timerOn); // at once

  printf("-- crash, brownout\n");
  for(int i=0;i<2;i++){
    driveMotors(65536, 65536); settle(); outLevel.clear(); matrix.clear(); events.clear(); // driving, from PWM
    if(i==0) panicHandler(nullptr, nullptr); else brownoutHandler();
    for(int p: {2,12,13,14,15}) CHECK(outLevel.count(p) && outLevel[p]==0 && matrix[p]==1); // all off PWM, low
    CHECK(events.size()==1 && events[0]=="enable 2 12 13 14 15");
  }

  printf("%d/%d checks passed\n",checks-fails,checks); return fails!=0;
}
