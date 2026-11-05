#pragma once
typedef void* esp_timer_handle_t;
typedef struct { void (*callback)(void*); void*arg; int dispatch_method; const char*name; bool skip; } esp_timer_create_args_t;
int esp_timer_create(const esp_timer_create_args_t*, esp_timer_handle_t*);
int esp_timer_start_once(esp_timer_handle_t, unsigned long long);

#include <stdint.h>
int64_t esp_timer_get_time();
