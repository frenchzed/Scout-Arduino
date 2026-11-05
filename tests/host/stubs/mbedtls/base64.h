#pragma once
// Strict stand-in for mbedtls_base64_decode: -1 on a bad character or length, -2 if dst is too small.
#include <stddef.h>
#include <string.h>
static int mbedtls_base64_decode(unsigned char *dst, size_t dlen, size_t *olen, const unsigned char *src, size_t slen){
  static const char *A="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  if (slen % 4) return -1; size_t n=0; unsigned v=0; int bits=0, pad=0;
  for (size_t i=0;i<slen;i++){ if (src[i]=='='){ if (i < slen-2) return -1; pad++; continue;} if (pad) return -1; const char*p=strchr(A,src[i]); if(!p||!src[i]) return -1;
    v=(v<<6)|(p-A); bits+=6; if(bits>=8){ bits-=8; if(n>=dlen) return -2; dst[n++]=(v>>bits)&0xff; } }
  *olen=n; return 0; }
