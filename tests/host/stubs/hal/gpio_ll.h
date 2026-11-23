#pragma once
#include <cstdint>
// The GPIO registers motors.cpp uses, recorded by motors_test.cpp
struct GpioEnableReg { void operator=(uint32_t mask); }; // A write turns these outputs on
struct gpio_dev_t { GpioEnableReg enable_w1ts; };
extern gpio_dev_t GPIO;
void gpio_ll_set_level(gpio_dev_t *hw, uint32_t gpio_num, uint32_t level);
void gpio_ll_matrix_out_default(gpio_dev_t *hw, uint32_t gpio_num);
void gpio_ll_func_sel(gpio_dev_t *hw, uint8_t gpio_num, uint32_t func);
