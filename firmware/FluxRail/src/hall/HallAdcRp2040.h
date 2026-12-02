#pragma once
#include "HallSampler.h"

namespace fluxrail {
namespace hall {
// 核心1唯一ADC所有者。公共层必须禁止analogRead/温度ADC/其他核同时访问。
// 不使用ADC IRQ/FIFO/DMA/硬件核FIFO。每路换mux后丢首样，再取12位结果。
class HallAdcRp2040 final : public AdcReader {
public:
  bool begin(); // 有界复位和READY等待，失败交公共RuntimeHealth。
  uint32_t nowUs() const override;
  bool read12(uint8_t channel, uint16_t &raw) override;

private:
  enum class Conversion : uint8_t { Ok, Timeout, Error };
  enum class Recovery : uint8_t { Idle, ResetDone, Ready, Retry };
  Conversion conversion(uint16_t &raw);
  void recordTimeout();
  bool serviceRecovery();
  uint32_t recovery_started_us_ = 0;
  uint8_t consecutive_timeouts_ = 0;
  Recovery recovery_ = Recovery::Idle;
  bool begun_ = false;
};
} // namespace hall
} // namespace fluxrail
