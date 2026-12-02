#pragma once
#include <stdint.h>

namespace ssi_test {
inline uint32_t now_us = 0;
}

inline uint32_t time_us_32() { return ssi_test::now_us; }
inline void busy_wait_us_32(uint32_t us) { ssi_test::now_us += us; }
