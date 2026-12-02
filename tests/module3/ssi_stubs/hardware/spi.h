#pragma once
#include <hardware/gpio.h>

enum spi_cpol_t { SPI_CPOL_0, SPI_CPOL_1 };
enum spi_cpha_t { SPI_CPHA_0, SPI_CPHA_1 };
enum spi_order_t { SPI_LSB_FIRST, SPI_MSB_FIRST };

struct spi_hw_t { uint32_t dr = 0; };
struct spi_inst_t {
  unsigned rx, cs, sck;
  spi_hw_t hw{};
  uint32_t frame = 0;
  unsigned init_calls = 0, deinit_calls = 0, rx_bytes = 0;
  bool initialized = false, mode_set = false, stall = false, connected = true;
  bool init_pins_idle = false, deinit_pins_idle = false;
};

namespace ssi_test {
inline spi_inst_t bus0{16, 17, 18};
inline spi_inst_t bus1{12, 13, 14};
inline bool pinsIdle(const spi_inst_t &spi) {
  const auto &cs = pins[spi.cs];
  const auto &sck = pins[spi.sck];
  return cs.function == GPIO_FUNC_SIO && cs.output && cs.level &&
         sck.function == GPIO_FUNC_SIO && sck.output && sck.level;
}
}

inline spi_inst_t *const spi0 = &ssi_test::bus0;
inline spi_inst_t *const spi1 = &ssi_test::bus1;
inline spi_hw_t *spi_get_hw(spi_inst_t *spi) { return &spi->hw; }
inline unsigned spi_init(spi_inst_t *spi, unsigned hz) {
  ++spi->init_calls;
  spi->init_pins_idle = ssi_test::pinsIdle(*spi);
  spi->initialized = true;
  spi->mode_set = false;
  return hz;
}
inline void spi_deinit(spi_inst_t *spi) {
  ++spi->deinit_calls;
  spi->deinit_pins_idle = ssi_test::pinsIdle(*spi);
  spi->initialized = false;
}
inline void spi_set_format(spi_inst_t *spi, unsigned bits, spi_cpol_t cpol,
                           spi_cpha_t cpha, spi_order_t order) {
  spi->mode_set = ssi_test::pinsIdle(*spi) && bits == 8 && cpol == SPI_CPOL_1 &&
                  cpha == SPI_CPHA_0 && order == SPI_MSB_FIRST;
}
inline bool spi_is_writable(spi_inst_t *spi) { return spi->initialized; }
inline bool spi_is_readable(spi_inst_t *spi) {
  if (ssi_test::pins[spi->cs].level) { spi->rx_bytes = 0; return false; }
  if (spi->stall) { ++ssi_test::now_us; return false; }
  if (!spi->initialized || !spi->mode_set || ssi_test::pins[spi->sck].function != GPIO_FUNC_SPI ||
      ssi_test::pins[spi->rx].function != GPIO_FUNC_SPI || spi->rx_bytes == 3) return false;
  const uint32_t word = spi->connected ? spi->frame : (ssi_test::pins[spi->rx].pull_up ? 0xffffffu : 0u);
  spi->hw.dr = (word >> (16 - 8 * spi->rx_bytes++)) & 0xffu;
  return true;
}
inline bool spi_is_busy(spi_inst_t *spi) { return spi->stall; }
