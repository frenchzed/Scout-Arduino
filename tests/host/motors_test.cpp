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
SerialT Serial; unsigned long millis(){ return 0; }

const uint32_t Full=2048;
// Each input's duty, for one motor
static bool inputs(int fwd, int rev, uint32_t f, uint32_t r){ return duty[fwd]==f && duty[rev]==r; }

int main(){
  printf("-- init\n");
  initMotors();
  CHECK(attached.size()==4);
  const int order[]={12,13,15,14};
  for(int i=0;i<4;i++) CHECK(attached[i].pin==order[i] && attached[i].freq==20000 && attached[i].bits==11 && attached[i].channel==i);
  for(int p: order) CHECK(duty[p]==0); // not what the channel had
  CHECK(mode[2]==OUTPUT && level[2]==HIGH && events.back()=="pin 2=1"); // woken last, once the inputs are low
  CHECK(shutdownHandler!=nullptr);

  printf("-- driving\n");
  // Drives 66 % of each period at most: IN2 is high (braking) the rest of it
  driveMotors(65536, -65536);
  CHECK(inputs(12,13,Full,697) && inputs(14,15,Full,697)); // full forward, full reverse (right reverse is IN4, 14): 1351 of 2048, 66 %
  driveMotors(32768, -32768); // half: 33 %
  CHECK(inputs(12,13,Full,Full-675) && inputs(14,15,Full,Full-675));
  driveMotors(-16384, 16384); // a quarter, the other way round
  CHECK(inputs(13,12,Full,Full-337) && inputs(15,14,Full,Full-337));
  driveMotors(1, -1); // almost nothing: both high, braking
  CHECK(inputs(12,13,Full,Full) && inputs(14,15,Full,Full));
  driveMotors(0, 0); // coasts: both low
  CHECK(inputs(12,13,0,0) && inputs(14,15,0,0));
  CHECK(level[2]==HIGH); // stopping doesn't put the driver to sleep

  printf("-- restart\n");
  driveMotors(65536, 65536); events.clear();
  shutdownHandler();
  CHECK(inputs(12,13,0,0) && inputs(14,15,0,0) && level[2]==LOW && events.back()=="pin 2=0");

  printf("%d/%d checks passed\n",checks-fails,checks); return fails!=0;
}
