#pragma once
typedef void (*brownout_callback_t)(void);
int esp_brownout_register_callback(brownout_callback_t callback); // Recorded by motors_test.cpp
