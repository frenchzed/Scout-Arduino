#pragma once
#include <map>
#include <string>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern std::map<std::string,int32_t> nvs; extern std::map<std::string,std::string> nvsStr; extern int nvsWrites; extern bool nvsOpenFails, nvsWriteFails;
extern int nvsGetStrMissing;
class Preferences { bool started=false; public:
  bool begin(const char*name, bool ro){ if(nvsOpenFails) return false; if(started) abort(); if(std::string(name)!="scout32"||ro) abort(); started=true; return true; }
  int32_t getInt(const char*k, int32_t d){ if(!started) return d; auto i=nvs.find(k); return i==nvs.end()?d:i->second; }
  size_t putInt(const char*k, int32_t v){ if(!started) return 0; if(strlen(k)>15) abort(); nvs[k]=v; nvsWrites++; return 4; }
  bool isKey(const char*k){ return started && (nvs.count(k)||nvsStr.count(k)); }
  String getString(const char*k, const String d){ if(!started) return d; auto i=nvsStr.find(k); if(i==nvsStr.end()){nvsGetStrMissing++; return d;} return String(i->second); }
  size_t putString(const char*k, const char*v){ if(!started) return 0; if(strlen(k)>15) abort(); if(nvsWriteFails) return 0; nvsStr[k]=v; nvsWrites++; return strlen(v); }
};
