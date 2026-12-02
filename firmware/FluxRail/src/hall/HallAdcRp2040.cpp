#include "HallAdcRp2040.h"
#include "../board/BoardConfig.h"
#include <hardware/adc.h>
#include <hardware/resets.h>
#include <pico/time.h>

namespace fluxrail {
namespace hall {
namespace {
constexpr uint8_t kTimeoutsBeforeReset = 3;
constexpr uint32_t kResetTimeoutUs = 100;
constexpr uint32_t kConversionTimeoutUs = 20;
constexpr uint32_t kAdcResetMask = 1u << RESET_ADC;

void resetAdc() {
  reset_block_num(RESET_ADC);
  unreset_block_num(RESET_ADC);
}

bool waitFor(const volatile uint32_t &reg, uint32_t mask, uint32_t timeout_us) {
  const uint32_t start = time_us_32();
  // 同时限制轮询次数，计时器停滞时也能退出。
  for (uint16_t poll = 0; poll < 1024; ++poll) {
    if (reg & mask)
      return true;
    if (time_us_32() - start >= timeout_us)
      break;
  }
  return false;
}

void configureAdc() {
  for (uint8_t i = 0; i < kChannels; ++i)
    adc_gpio_init(board::kHallPins[i]);
  adc_set_round_robin(0);
  adc_set_temp_sensor_enabled(false);
  adc_fifo_setup(false, false, 0, false, false);
  adc_irq_set_enabled(false);
  adc_set_clkdiv(0);
}
} // namespace

uint32_t HallAdcRp2040::nowUs() const { return time_us_32(); }
bool HallAdcRp2040::begin() {
  if (begun_)
    return true;
  // SDK adc_init/adc_read有无期限的等待；此处使用同一寄存器语义加明确超时。
  resetAdc();
  if (!waitFor(resets_hw->reset_done, kAdcResetMask, kResetTimeoutUs))
    return false;
  adc_hw->cs = ADC_CS_EN_BITS;
  if (!waitFor(adc_hw->cs, ADC_CS_READY_BITS, kResetTimeoutUs))
    return false;
  configureAdc();
  begun_ = true;
  return true;
}
HallAdcRp2040::Conversion HallAdcRp2040::conversion(uint16_t &raw) {
  if (!(adc_hw->cs & ADC_CS_READY_BITS))
    return Conversion::Timeout;
  hw_set_bits(&adc_hw->cs, ADC_CS_START_ONCE_BITS);
  if (!waitFor(adc_hw->cs, ADC_CS_READY_BITS, kConversionTimeoutUs))
    return Conversion::Timeout;
  if (adc_hw->cs & ADC_CS_ERR_BITS)
    return Conversion::Error;
  raw = static_cast<uint16_t>(adc_hw->result & 0x0fffu);
  return Conversion::Ok;
}
void HallAdcRp2040::recordTimeout() {
  if (++consecutive_timeouts_ < kTimeoutsBeforeReset)
    return;
  consecutive_timeouts_ = 0;
  resetAdc();
  recovery_ = Recovery::ResetDone;
  recovery_started_us_ = nowUs();
}
bool HallAdcRp2040::serviceRecovery() {
  // 每次采样只检查一次寄存器；等待期间继续服务其他输入。
  if (recovery_ == Recovery::Retry) {
    recordTimeout();
    return false;
  }
  if (recovery_ == Recovery::ResetDone) {
    if (!(resets_hw->reset_done & kAdcResetMask)) {
      if (nowUs() - recovery_started_us_ >= kResetTimeoutUs)
        recovery_ = Recovery::Retry;
      return false;
    }
    adc_hw->cs = ADC_CS_EN_BITS;
    recovery_ = Recovery::Ready;
    recovery_started_us_ = nowUs();
  }
  if (recovery_ == Recovery::Ready) {
    if (!(adc_hw->cs & ADC_CS_READY_BITS)) {
      if (nowUs() - recovery_started_us_ >= kResetTimeoutUs)
        recovery_ = Recovery::Retry;
      return false;
    }
    configureAdc();
    recovery_ = Recovery::Idle;
  }
  return true;
}
bool HallAdcRp2040::read12(uint8_t channel, uint16_t &raw) {
  if (!begun_ || channel >= kChannels || !serviceRecovery())
    return false;
  if (!(adc_hw->cs & ADC_CS_READY_BITS)) {
    recordTimeout();
    return false;
  }
  adc_select_input(board::kHallPins[channel] - 26);
  uint16_t discarded = 0;
  Conversion result = conversion(discarded);
  if (result == Conversion::Ok)
    result = conversion(raw);
  if (result == Conversion::Timeout)
    recordTimeout();
  else
    consecutive_timeouts_ = 0;
  return result == Conversion::Ok;
}
} // namespace hall
} // namespace fluxrail
