#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
struct UpdateT { size_t size=0, written=0, partSize=1966080; std::string data; bool running=false, ended=false, aborted=false; const char*err="No Error"; bool failWriteAt0=false;
  bool begin(size_t s){ if(s>partSize){err="Not Enough Space";return false;} size=s; written=0; data.clear(); running=true; ended=aborted=false; err="No Error"; return true; }
  size_t write(uint8_t*b,size_t n){ if(written==0 && b[0]!=0xE9){err="Magic byte is wrong, not 0xE9";return 0;} data.append((char*)b,n); written+=n; return n; }
  bool end(){ if(written!=size){err="Bad Size Given";return false;} ended=true; running=false; return true; }
  void abort(){ aborted=true; running=false; }
  const char* errorString(){ return err; } };
extern UpdateT Update;
