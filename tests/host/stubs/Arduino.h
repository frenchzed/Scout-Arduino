#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <string>
#include <map>
#include <algorithm>
using std::min;
#include <ctype.h>
struct String { std::string s; String(){} String(const char*c):s(c){} String(const std::string&x):s(x){}
  const char*c_str() const {return s.c_str();} unsigned length() const {return s.size();}
  bool operator==(const char*c) const {return s==c;} };
#define constrain(amt,low,high) ((amt)<(low)?(low):((amt)>(high)?(high):(amt)))
unsigned long millis();
void ledcWrite(int pin, uint32_t duty);
void digitalWrite(int pin, int v);
#define LOW 0
#define HIGH 1
#define OUTPUT 3
void pinMode(int pin, int mode);
bool ledcAttachChannel(uint8_t pin, uint32_t freq, uint8_t resolution, uint8_t channel);
struct arduino_panic_info_t; typedef void (*arduino_panic_handler_t)(arduino_panic_info_t *info, void *arg);
void set_arduino_panic_handler(arduino_panic_handler_t handler, void *arg);
struct SerialT { void println(const char*s){printf("  [serial] %s\n",s);} template<class...A> void printf(const char*f,A...a){::printf("  [serial] ");::printf(f,a...);} };
extern SerialT Serial;

struct EspT { uint32_t heap=50000, heapMin=40000, block=30000, psram=4000000; uint32_t getFreeHeap(){return heap;} uint32_t getMinFreeHeap(){return heapMin;} uint32_t getMaxAllocHeap(){return block;} uint32_t getFreePsram(){return psram;} };
extern EspT ESP; extern bool havePsram; inline bool psramFound(){return havePsram;}
#include <cmath>
float temperatureRead();
uint32_t ulTaskGetIdleRunTimeCounterForCore(int core);
