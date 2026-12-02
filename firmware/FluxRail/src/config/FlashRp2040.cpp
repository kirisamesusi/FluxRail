#include "FlashRp2040.h"
#include <Arduino.h>
#include <hardware/flash.h>
#include <hardware/sync.h>
#include <hardware/watchdog.h>
#include <string.h>
#ifndef FLUXRAIL_STORAGE_PARTITION
#error                                                                         \
    "Use tests/integration/compile_firmware.py with reserved independent Flash slots"
#endif
extern "C" uint8_t __flash_binary_end, _EEPROM_start, _FS_start, _FS_end;
namespace fluxrail {
namespace config {
namespace {
uint32_t __no_inline_not_in_flash_func(readJedecCapacity)() {
  const uint32_t irq = save_and_disable_interrupts();
  uint8_t tx[4] = {0x9f, 0, 0, 0}, rx[4]{};
  flash_do_cmd(tx, rx, sizeof(tx));
  restore_interrupts(irq);
  if (rx[1] == 0 || rx[1] == 0xff || rx[2] == 0 || rx[2] == 0xff ||
      rx[3] < 0x11 || rx[3] > 0x1a)
    return 0;
  return uint32_t(1) << rx[3];
}
} // namespace
void FlashRp2040::probeCapacity() {
  // Called before Core1 starts and before the first configuration-slot read.
  if (!probed_) {
    capacity_bytes_ = readJedecCapacity();
    probed_ = true;
  }
}
bool FlashRp2040::available() const {
  return probed_ && capacity_bytes_ >= 0x400000u &&
         kSlotOffset[1] + kSlotBytes <= capacity_bytes_ &&
         uintptr_t(&__flash_binary_end) <= XIP_BASE + kSlotOffset[0] &&
         uintptr_t(&_EEPROM_start) == XIP_BASE + 0x3ff000 &&
         uintptr_t(&_FS_start) == uintptr_t(&_FS_end);
}
bool FlashRp2040::read(uint8_t slot, uint32_t off, uint8_t *data,
                       uint32_t len) {
  if (!available() || slot > 1 || off > kSlotBytes || len > kSlotBytes - off)
    return false;
  memcpy(data,
         reinterpret_cast<const void *>(XIP_BASE + kSlotOffset[slot] + off),
         len);
  return true;
}
bool FlashRp2040::erase(uint8_t slot) {
  if (!available() || slot > 1)
    return false;
  for (uint32_t off = 0; off < kSlotBytes; off += FLASH_SECTOR_SIZE) {
    watchdog_update();
    const uint32_t irq = save_and_disable_interrupts();
    rp2040.idleOtherCore();
    flash_range_erase(kSlotOffset[slot] + off, FLASH_SECTOR_SIZE);
    rp2040.resumeOtherCore();
    restore_interrupts(irq);
  }
  return true;
}
bool FlashRp2040::program(uint8_t slot, uint32_t off, const uint8_t *data,
                          uint32_t len) {
  if (!available() || slot > 1 || off % 256 || len != 256 ||
      off > kSlotBytes - len)
    return false;
  if (uintptr_t(data) < 0x20000000 || uintptr_t(data) > 0x20042000 - len)
    return false;
  watchdog_update();
  const uint32_t irq = save_and_disable_interrupts();
  rp2040.idleOtherCore();
  flash_range_program(kSlotOffset[slot] + off, data, len);
  rp2040.resumeOtherCore();
  restore_interrupts(irq);
  return true;
}
} // namespace config
} // namespace fluxrail
