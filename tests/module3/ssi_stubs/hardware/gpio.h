#pragma once
#include <pico/time.h>

enum gpio_function_t { GPIO_FUNC_SIO, GPIO_FUNC_SPI };
constexpr bool GPIO_IN = false, GPIO_OUT = true;

namespace ssi_test {
struct Pin {
  gpio_function_t function = GPIO_FUNC_SIO;
  bool output = false, level = false, pull_up = false, pull_down = false;
  bool used_as_spi = false;
  uint32_t high_since_us = 0, low_since_us = 0, function_since_us = 0;
};
inline Pin pins[30];
}

inline void gpio_init(unsigned pin) {
  auto &p = ssi_test::pins[pin];
  p.function = GPIO_FUNC_SIO;
  p.output = p.level = false;
}
inline void gpio_set_dir(unsigned pin, bool output) { ssi_test::pins[pin].output = output; }
inline void gpio_put(unsigned pin, bool level) {
  auto &p = ssi_test::pins[pin];
  if (level && !p.level) p.high_since_us = time_us_32();
  if (!level && p.level) p.low_since_us = time_us_32();
  p.level = level;
}
inline bool gpio_get(unsigned pin) { return ssi_test::pins[pin].level; }
inline void gpio_pull_up(unsigned pin) { ssi_test::pins[pin].pull_up = true; }
inline void gpio_pull_down(unsigned pin) { ssi_test::pins[pin].pull_down = true; }
inline void gpio_set_function(unsigned pin, gpio_function_t function) {
  auto &p = ssi_test::pins[pin];
  p.function = function;
  p.function_since_us = time_us_32();
  p.used_as_spi |= function == GPIO_FUNC_SPI;
}
