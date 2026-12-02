#include "app/ConfigCoordinator.h"
#include "common/FirmwareInfo.h"
#include "protocol/ConfigProtocol.h"
#include "realtime/InputWorker.h"
#include "usb/CdcTransport.h"
#include <Adafruit_TinyUSB.h>
#include <stddef.h>
using namespace fluxrail;
extern "C" void *memset(void *d, int v, size_t n) {
  auto p = static_cast<uint8_t *>(d);
  for (size_t i = 0; i < n; ++i)
    p[i] = v;
  return d;
}
extern "C" void *memcpy(void *d, const void *s, size_t n) {
  auto p = static_cast<uint8_t *>(d);
  auto q = static_cast<const uint8_t *>(s);
  for (size_t i = 0; i < n; ++i)
    p[i] = q[i];
  return d;
}
extern "C" size_t strlen(const char *s) {
  size_t n = 0;
  while (s[n])
    ++n;
  return n;
}
extern "C" int memcmp(const void *a, const void *b, size_t n) {
  auto p = static_cast<const uint8_t *>(a);
  auto q = static_cast<const uint8_t *>(b);
  for (size_t i = 0; i < n; ++i)
    if (p[i] != q[i])
      return int(p[i]) - int(q[i]);
  return 0;
}
void operator delete(void *) noexcept {}
void operator delete(void *, size_t) noexcept {}
extern "C" void __cxa_pure_virtual() {
  for (;;) {
  }
}
// 指令测试不运行系统启动器；仅为项目函数静态单例提供最小C++运行时钩子。
// ARM EABI的guard是32位；不得按桌面Itanium的64位guard覆盖紧邻单例。
extern "C" int __cxa_guard_acquire(uint32_t *guard) { return !*guard; }
extern "C" void __cxa_guard_release(uint32_t *guard) { *guard = 1; }
extern "C" void __cxa_guard_abort(uint32_t *) {}
extern "C" int atexit(void (*)()) { return 0; }
extern "C" int __aeabi_atexit(void *, void (*)(void *), void *) { return 0; }
extern "C" {
void *__dso_handle = nullptr;
mutex_t __usb_mutex;
}

volatile uint32_t checks = 0;
#define CHECK(c)                                                               \
  do {                                                                         \
    ++checks;                                                                  \
    if (!(c))                                                                  \
      return __LINE__;                                                         \
  } while (0)
size_t length(const char *s) {
  size_t n = 0;
  while (s[n])
    ++n;
  return n;
}
bool contains(const char *s, const char *part) {
  for (size_t i = 0; s[i]; ++i) {
    size_t j = 0;
    while (part[j] && s[i + j] && s[i + j] == part[j])
      ++j;
    if (!part[j])
      return true;
  }
  return false;
}
struct Port : protocol::CdcPort {
  char rx[12000]{}, tx[16000]{};
  uint32_t n = 0, pos = 0, out = 0, max_read_tick = 0, max_write_tick = 0,
           reads = 0;
  uint32_t write_limit = 64;
  bool online = true, observed = true;
  bool connectionState(bool &v) override {
    if (!observed)
      return false;
    v = online;
    return true;
  }
  int32_t readByte() override {
    ++reads;
    return pos < n ? static_cast<uint8_t>(rx[pos++]) : -1;
  }
  uint32_t write(const char *p, uint32_t count) override {
    if (count > max_write_tick)
      max_write_tick = count;
    if (count > write_limit)
      count = write_limit;
    for (uint32_t i = 0; i < count && out + 1 < sizeof(tx); ++i)
      tx[out++] = p[i];
    tx[out] = 0;
    return count;
  }
  void append(const char *s) {
    while (*s && n < sizeof(rx))
      rx[n++] = *s++;
  }
  void clearOutput() {
    out = 0;
    tx[0] = 0;
  }
};
struct Sink : keyboard::ActionSink {
  bool blocked = false;
  bool tryKeyboard(const common::KeyboardState &) override { return !blocked; }
  bool tryMouseButtons(uint8_t) override { return !blocked; }
};
struct Host : protocol::ConfigHost {
  realtime::RealtimeBridge bridge;
  keyboard::ActionMapper mapper;
  realtime::InputWorker worker{bridge};
  app::ConfigCoordinator coordinator{bridge, mapper};
  Sink sink;
  common::RuntimeConfig requested;
  uint32_t now = 0, apply_calls = 0;
  bool accept = true;
  Host() {
    requested.keyboard = keyboard::defaultKeyboardConfig();
    worker.begin(0, 0);
    coordinator.start(requested, now);
    for (uint8_t i = 0; i < 30; ++i)
      tick();
  }
  void tick() {
    now += 500;
    worker.service(0, now);
    coordinator.service(now, sink);
  }
  const common::RuntimeConfig &appliedConfig() const override {
    return coordinator.appliedConfig();
  }
  uint32_t requestedRevision() const override { return requested.revision; }
  bool ready() const override { return coordinator.ready(); }
  bool busy() const override { return coordinator.busy(); }
  bool failed() const override { return coordinator.failed(); }
  uint16_t physicalMask() const override { return 0x81; }
  const char *serial() const override { return "0123456789ABCDEF"; }
  bool apply(const common::RuntimeConfig &c, uint32_t time) override {
    ++apply_calls;
    if (!accept || !coordinator.start(c, time))
      return false;
    requested = c;
    return true;
  }
};
void service(protocol::ConfigProtocol &p, Port &port, Host &h,
             bool tick = true) {
  if (tick)
    h.tick();
  const auto before = port.reads;
  p.service(h.now, port, h);
  const auto cost = port.reads - before;
  if (cost > port.max_read_tick)
    port.max_read_tick = cost;
}
void drain(protocol::ConfigProtocol &p, Port &port, Host &h,
           uint32_t loops = 120) {
  for (uint32_t i = 0; i < loops; ++i)
    service(p, port, h);
}
void request(Port &p, uint32_t id, const char *op, const char *payload = "{}",
             uint32_t version = 1) {
  protocol::JsonWriter w(p.rx + p.n, sizeof(p.rx) - p.n);
  w.literal("{\"protocol_version\":");
  w.number(version);
  w.literal(",\"id\":");
  w.number(id);
  w.literal(",\"op\":\"");
  w.literal(op);
  w.literal("\",\"payload\":");
  w.literal(payload);
  w.literal("}\n");
  p.n += w.size();
}
void setRequest(Port &p, const common::RuntimeConfig &c, uint32_t id,
                uint32_t revision) {
  protocol::JsonWriter w(p.rx + p.n, sizeof(p.rx) - p.n);
  w.literal("{\"protocol_version\":1,\"id\":");
  w.number(id);
  w.literal(",\"op\":\"set_config\",\"payload\":{\"expected_revision\":");
  w.number(revision);
  w.literal(",\"config\":");
  protocol::encodeRuntime(w, c);
  w.literal("}}\n");
  p.n += w.size();
}
extern "C" int test_protocol_json_and_runtime_atomic_validation() {
  protocol::Json j;
  uint32_t n = 777;
  const char *bad[] = {"",
                       "{}{}",
                       "{",
                       "[1,]",
                       "{\"x\":01}",
                       "{\"x\":truefalse}",
                       "{\"x\":-}",
                       "{\"x\":1.}",
                       "{\"x\":1e+}",
                       "{\"x\":\"\\q\"}",
                       "{\"x\":\"\\u00xx\"}",
                       "{\"x\":\"\n\"}"};
  for (auto s : bad)
    CHECK(!j.parse(s, length(s)));
  const char *max = "4294967295";
  CHECK(j.parse(max, length(max)) && j.uintValue(0, n) && n == UINT32_MAX);
  const char *big = "4294967296";
  CHECK(j.parse(big, length(big)) && !j.uintValue(0, n) && n == UINT32_MAX);
  const char *frac = "1.0";
  CHECK(j.parse(frac, 3) && !j.uintValue(0, n));
  const char *dupe = "{\"id\":1,\"id\":2}";
  CHECK(j.parse(dupe, length(dupe)) &&
        j.field(0, "id") == protocol::Json::kMissing);
  char nested[60];
  for (uint8_t i = 0; i < 14; ++i)
    nested[i] = '[';
  nested[14] = '0';
  for (uint8_t i = 0; i < 14; ++i)
    nested[15 + i] = ']';
  CHECK(!j.parse(nested, 29));
  char many[900];
  for (uint16_t i = 0; i < 400; ++i) {
    many[2 * i + 1] = '0';
    many[2 * i + 2] = ',';
  }
  many[0] = '[';
  many[800] = ']';
  CHECK(!j.parse(many, 801));
  common::RuntimeConfig c;
  c.keyboard = keyboard::defaultKeyboardConfig();
  c.keyboard.bindings[10] = {common::ActionType::MouseButton, 0, 0, 4};
  c.lighting.per_key = true;
  c.lighting.key_colors[9] = {1, 2, 3};
  char bytes[4096];
  protocol::JsonWriter w(bytes, sizeof(bytes));
  protocol::encodeRuntime(w, c);
  CHECK(w.ok());
  CHECK(j.parse(bytes, w.size()));
  common::RuntimeConfig result;
  CHECK(protocol::decodeRuntime(j, 0, result));
  CHECK(result.keyboard.bindings[10].button == 4 &&
        result.keyboard.bindings[7].usage == 4 &&
        result.lighting.key_colors[9].b == 3);
  for (uint16_t size = 0; size < w.size(); ++size)
    CHECK(!j.parse(bytes, size));
  c.lighting.brightness_level = 101;
  protocol::JsonWriter invalid(bytes, sizeof(bytes));
  protocol::encodeRuntime(invalid, c);
  CHECK(j.parse(bytes, invalid.size()));
  result.revision = 93;
  result.lighting.brightness_level = 71;
  CHECK(!protocol::decodeRuntime(j, 0, result) && result.revision == 93 &&
        result.lighting.brightness_level == 71);
  protocol::JsonWriter tiny(bytes, 2);
  tiny.number(UINT32_MAX);
  CHECK(!tiny.ok() && tiny.size() == 2);
  return 0;
}
extern "C" int test_protocol_handshake_partial_and_backpressure() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  CHECK(h.ready());
  port.append("{\"protocol_version\":1,\"id\":1,\"op\":\"hello\",\"payload\":");
  drain(p, port, h, 3);
  CHECK(port.out == 0);
  port.append("{}}\n");
  port.write_limit = 0;
  drain(p, port, h, 10);
  CHECK(port.out == 0);
  const auto first = port.pos;
  request(port, 2, "get_config");
  drain(p, port, h, 10);
  CHECK(port.pos == first);
  port.write_limit = 7;
  drain(p, port, h, 600);
  CHECK(contains(port.tx, "\"id\":1,\"ok\":true"));
  CHECK(contains(port.tx, "\"firmware_version\":\"" FLUXRAIL_FIRMWARE_VERSION "\""));
  CHECK(contains(port.tx, "\"firmware_id\":\"FLUXRAIL-FW-V1\"") &&
        contains(port.tx, "\"firmware_board\":\"fluxrail-rp2040-4mib\"") &&
        contains(port.tx, "\"firmware_metadata_format\":1"));
  CHECK(contains(port.tx, "0123456789ABCDEF") &&
        contains(port.tx, "\"flash_save\":false") &&
        contains(port.tx, "\"io4\":false"));
  CHECK(contains(port.tx, "\"id\":2,\"ok\":true") &&
        contains(port.tx, "\"scope\":\"runtime_module1\""));
  CHECK(port.max_read_tick <= 128 && port.max_write_tick <= 64 &&
        h.apply_calls == 0);
  port.clearOutput();
  request(port, 3, "get_status");
  drain(p, port, h);
  CHECK(contains(port.tx, "\"physical_mask\":129"));
  return 0;
}
extern "C" int test_protocol_errors_and_line_resynchronization() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  request(port, 1, "hello", "{}", 2);
  request(port, 2, "save_config");
  request(port, 3, "hello", "{\"x\":0}");
  port.append("{\"protocol_version\":1,\"id\":4,\"id\":5,\"op\":\"restore_"
              "defaults\",\"payload\":{\"expected_revision\":1}}\n");
  for (uint16_t i = 0; i < 4097; ++i)
    port.rx[port.n++] = ' ';
  port.append("{\"protocol_version\":1,\"id\":6,\"op\":\"restore_defaults\","
              "\"payload\":{\"expected_revision\":1}}\n");
  request(port, 7, "get_config");
  drain(p, port, h, 400);
  CHECK(contains(port.tx, "PROTOCOL_MISMATCH") &&
        contains(port.tx, "UNSUPPORTED_OPERATION") &&
        contains(port.tx, "INVALID_PAYLOAD") &&
        contains(port.tx, "INVALID_REQUEST") &&
        contains(port.tx, "LINE_TOO_LONG"));
  CHECK(contains(port.tx, "\"id\":7,\"ok\":true") && h.apply_calls == 0 &&
        p.stats().overlong_lines == 1);
  port.clearOutput();
  // Exactly 4096 bytes before LF is valid, including trailing whitespace.
  request(port, 8, "hello");
  --port.n;
  const auto begin = port.pos;
  while (port.n - begin < 4096)
    port.rx[port.n++] = ' ';
  port.rx[port.n++] = '\n';
  drain(p, port, h, 150);
  CHECK(contains(port.tx, "\"id\":8,\"ok\":true") &&
        p.stats().overlong_lines == 1);
  return 0;
}
extern "C" int test_protocol_dual_core_apply_and_revision_conflict() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  auto c = h.appliedConfig();
  c.keyboard.bindings[7] = {common::ActionType::Keyboard, 0x2c, 2, 0};
  c.indicator_color = {1, 2, 3};
  h.sink.blocked = true;
  setRequest(port, c, 11, 1);
  drain(p, port, h, 40);
  CHECK(h.apply_calls == 1 && h.busy() && !h.ready() && port.out == 0);
  CHECK(h.appliedConfig().revision == 1 &&
        h.appliedConfig().indicator_color.r == 255);
  request(port, 12, "get_config");
  const auto pending_position = port.pos;
  drain(p, port, h, 20);
  CHECK(port.pos == pending_position && port.out == 0);
  h.sink.blocked = false;
  drain(p, port, h, 150);
  CHECK(h.ready() && h.appliedConfig().revision == 2 &&
        h.appliedConfig().keyboard.bindings[7].usage == 0x2c);
  CHECK(contains(port.tx, "\"id\":11,\"ok\":true,\"revision\":2") &&
        contains(port.tx, "\"id\":12,\"ok\":true"));
  CHECK(contains(port.tx, "\"saved_revision\":null,\"dirty\":true"));
  port.clearOutput();
  setRequest(port, c, 13, 1);
  drain(p, port, h);
  CHECK(contains(port.tx, "REVISION_CONFLICT") && h.apply_calls == 1);
  port.clearOutput();
  c.keyboard.retrigger_gap_us = 100001;
  setRequest(port, c, 14, 2);
  drain(p, port, h);
  CHECK(contains(port.tx, "INVALID_CONFIG") && h.apply_calls == 1);
  port.clearOutput();
  request(port, 15, "restore_defaults", "{\"expected_revision\":2}");
  drain(p, port, h);
  CHECK(h.apply_calls == 2 && h.appliedConfig().revision == 3 &&
        h.appliedConfig().keyboard.bindings[7].usage == 4);
  CHECK(contains(port.tx, "\"id\":15,\"ok\":true"));
  return 0;
}
extern "C" int test_protocol_disconnect_busy_timeout_wrap() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  port.append("{\"protocol_version\":1,");
  service(p, port, h);
  port.online = false;
  service(p, port, h);
  port.online = true;
  request(port, 1, "get_config");
  drain(p, port, h);
  CHECK(!contains(port.tx, "INVALID_JSON") &&
        contains(port.tx, "\"id\":1,\"ok\":true"));
  port.clearOutput();
  port.observed = false;
  request(port, 2, "hello");
  const auto pos = port.pos;
  drain(p, port, h, 3);
  CHECK(port.pos == pos);
  port.observed = true;
  drain(p, port, h);
  port.clearOutput();
  h.sink.blocked = true;
  auto c = h.appliedConfig();
  setRequest(port, c, 3, 1);
  drain(p, port, h, 30);
  CHECK(h.busy() && port.out == 0);
  port.online = false;
  service(p, port, h);
  h.sink.blocked = false;
  for (uint8_t i = 0; i < 30; ++i)
    h.tick();
  port.online = true;
  request(port, 4, "get_config");
  drain(p, port, h);
  CHECK(h.appliedConfig().revision == 2 && !contains(port.tx, "\"id\":3") &&
        contains(port.tx, "\"id\":4,\"ok\":true,\"revision\":2"));
  port.clearOutput();
  h.accept = false;
  setRequest(port, c, 5, 2);
  drain(p, port, h);
  CHECK(contains(port.tx, "BUSY"));
  h.accept = true;
  port.clearOutput();
  h.now = UINT32_MAX - 10000;
  h.sink.blocked = true;
  setRequest(port, c, 6, 2);
  drain(p, port, h, 30);
  CHECK(port.out == 0);
  h.now += 2000001;
  service(p, port, h);
  drain(p, port, h, 30);
  CHECK(contains(port.tx, "APPLY_FAILED"));
  return 0;
}

extern "C" int test_protocol_timeout_and_revision_wrap() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  auto c = h.appliedConfig();
  c.revision = UINT32_MAX;
  CHECK(h.coordinator.start(c, h.now));
  h.requested = c;
  for (uint8_t i = 0; i < 30; ++i)
    h.tick();
  CHECK(h.appliedConfig().revision == UINT32_MAX);
  setRequest(port, c, UINT32_MAX, UINT32_MAX);
  drain(p, port, h);
  CHECK(h.appliedConfig().revision == 1);
  CHECK(contains(port.tx, "\"id\":4294967295,\"ok\":true,\"revision\":1"));
  port.clearOutput();
  h.now = UINT32_MAX - 5000;
  setRequest(port, c, 1, 1);
  for (uint8_t i = 0; i < 30; ++i)
    service(p, port, h, false);
  CHECK(h.apply_calls == 2 && h.busy() && port.out == 0);
  h.now += protocol::ConfigProtocol::kApplyTimeoutUs;
  service(p, port, h, false);
  for (uint8_t i = 0; i < 30; ++i)
    service(p, port, h, false);
  CHECK(contains(port.tx, "APPLY_TIMEOUT") && p.stats().apply_timeouts == 1 &&
        h.busy());
  return 0;
}
extern "C" int test_cdc_transport_guard_dtr_and_partial_write() {
  usb::CdcTransport port;
  bool online = false;
  CHECK(port.connectionState(online) && online);
  mockcdc::rx[0] = 'A';
  mockcdc::rx_n = 1;
  CHECK(port.readByte() == 'A' && port.readByte() == -1);
  mockcdc::capacity = 5;
  mockcdc::copy_limit = 2;
  CHECK(port.write("hello", 5) == 2 && mockcdc::tx_n == 2 &&
        mockcdc::tx[0] == 'h' && mockcdc::tx[1] == 'e' &&
        mockcdc::flushes == 1);
  mockcdc::capacity = 0;
  CHECK(port.write("x", 1) == 0 && mockcdc::flushes == 1);
  __usb_mutex.locked = true;
  CHECK(!port.connectionState(online) && online);
  CHECK(port.readByte() == -1 && port.write("x", 1) == 0);
  __usb_mutex.locked = false;
  mockcdc::rx_n = 2;
  mockcdc::connected = false;
  CHECK(port.connectionState(online) && !online);
  CHECK(mockcdc::rx_pos == 2 && mockcdc::tx_n == 0 && port.readByte() == -1 &&
        port.write("x", 1) == 0);
  mockcdc::connected = true;
  mockusb::suspended = true;
  CHECK(port.connectionState(online) && !online);
  mockusb::suspended = false;
  mockusb::mounted = false;
  CHECK(port.connectionState(online) && !online);
  CHECK(mockusb::unlocked_access == 0 && !__usb_mutex.locked);
  return 0;
}

extern "C" int test_runtime_rejects_invalid_actions_and_lighting() {
  protocol::Json j;
  char bytes[4096];
  common::RuntimeConfig c;
  c.keyboard = keyboard::defaultKeyboardConfig();
  common::RuntimeConfig out;
  out.revision = 37;
  out.keyboard.retrigger_gap_us = 99;
  for (uint8_t variant = 0; variant < 9; ++variant) {
    auto bad = c;
    if (variant == 0)
      bad.keyboard.bindings[0] = {common::ActionType::Keyboard, 0, 0, 0};
    if (variant == 1)
      bad.keyboard.bindings[0] = {common::ActionType::MouseButton, 0, 0, 3};
    if (variant == 2)
      bad.keyboard.retrigger_gap_us = 100001;
    if (variant == 3)
      bad.scan.press_debounce_us = 20001;
    if (variant == 4)
      bad.scan.release_debounce_us = 20001;
    if (variant == 5)
      bad.lighting.brightness_level = 101;
    if (variant == 6)
      bad.lighting.period_ms = 99;
    if (variant == 7)
      bad.lighting.period_ms = 60001;
    if (variant == 8)
      bad.keyboard.bindings[11] = {common::ActionType::Keyboard, 0xdf, 0, 0};
    protocol::JsonWriter w(bytes, sizeof(bytes));
    protocol::encodeRuntime(w, bad);
    CHECK(w.ok() && j.parse(bytes, w.size()));
    CHECK(!protocol::decodeRuntime(j, 0, out));
    CHECK(out.revision == 37 && out.keyboard.retrigger_gap_us == 99);
  }
  // Duplicate source identifiers are rejected even if every action is valid.
  protocol::JsonWriter w(bytes, sizeof(bytes));
  protocol::encodeRuntime(w, c);
  const auto size = w.size();
  uint16_t position = 0;
  // Use known canonical field location, without requiring a null-terminated
  // writer.
  const char *source = "\"source_id\":0";
  for (uint16_t x = 0; static_cast<size_t>(x) + 13 < size; ++x) {
    uint16_t z = 0;
    while (source[z] && bytes[x + z] == source[z])
      ++z;
    if (!source[z]) {
      position = x + 12;
      break;
    }
  }
  CHECK(position > 0);
  bytes[position] = '1';
  CHECK(j.parse(bytes, size) && !protocol::decodeRuntime(j, 0, out));
  return 0;
}
extern "C" int test_protocol_envelope_rejects_noncanonical_fields() {
  Host h;
  Port port;
  protocol::ConfigProtocol p;
  const char *cases[] = {
      "{\"protocol_version\":1,\"id\":0,\"op\":\"hello\",\"payload\":{}}\n",
      "{\"protocol_version\":1,\"id\":4294967296,\"op\":\"hello\",\"payload\":{"
      "}}\n",
      "{\"protocol_version\":1,\"id\":1.0,\"op\":\"hello\",\"payload\":{}}\n",
      "{\"protocol_version\":1,\"id\":1,\"op\":0,\"payload\":{}}\n",
      "{\"protocol_version\":1,\"id\":2,\"op\":\"hello\",\"payload\":{},"
      "\"extra\":1}\n",
      "{\"protocol_version\":1,\"id\":3,\"op\":\"restore_defaults\","
      "\"payload\":{\"expected_revision\":1,\"expected_revision\":1}}\n",
      "{\"protocol_version\":1,\"id\":4,\"op\":\"restore_defaults\","
      "\"payload\":{\"expected_revision\":-1}}\n",
      "{\"protocol_version\":1,\"id\":5,\"op\":\"set_config\",\"payload\":{"
      "\"expected_revision\":1,\"config\":{}}}\n"};
  for (auto s : cases) {
    port.clearOutput();
    port.append(s);
    drain(p, port, h);
    CHECK(contains(port.tx, "\"ok\":false"));
    CHECK(h.apply_calls == 0 && h.appliedConfig().revision == 1);
  }
  return 0;
}

// ---- Wave 2B: 后端高可用故障注入 ----
// HaHost在基础Host上增加：遥测快照/路由诊断/状态新字段，以及对
// rebootResponseComplete的记录，用来验证CDC TX卡死后协议层对主机的通知。
struct HaHost : Host {
  common::DeviceConfig device{};
  common::MotionSnapshot snapshot{};
  protocol::RoutingDiagnostics routing{};
  bool boot_ok = false, reboot_ready = false, flash_ok = false;
  uint8_t sensor_mask = 0;
  uint32_t flash_bytes = 0, recoveries = 0, core0 = 0, saved = 0;
  uint32_t reboot_calls = 0, reboot_delivered_calls = 0, last_reboot_now = 0;
  bool last_delivered = true;
  const common::DeviceConfig *deviceConfig() const override { return &device; }
  uint32_t savedRevision() const override { return saved; }
  uint32_t flashBytes() const override { return flash_bytes; }
  bool flashOk() const override { return flash_ok; }
  uint32_t appRecoveries() const override { return recoveries; }
  uint32_t core0MaxUs() const override { return core0; }
  uint8_t sensorFaultMask() const override { return sensor_mask; }
  protocol::RoutingDiagnostics routingDiagnostics() const override {
    return routing;
  }
  bool motionAvailable() const override { return true; }
  const common::MotionSnapshot *motionSnapshot() const override {
    return &snapshot;
  }
  bool bootloader(uint32_t) override { return boot_ok; }
  bool rebootReady() const override { return reboot_ready; }
  void rebootResponseComplete(bool delivered, uint32_t t) override {
    ++reboot_calls;
    if (delivered)
      ++reboot_delivered_calls;
    last_delivered = delivered;
    last_reboot_now = t;
  }
};
static bool kindIs(const protocol::Json &j, uint16_t t, protocol::JsonKind k) {
  return t != protocol::Json::kMissing && j[t].kind == k;
}
static bool isBool(const protocol::Json &j, uint16_t t) {
  return kindIs(j, t, protocol::JsonKind::True) ||
         kindIs(j, t, protocol::JsonKind::False);
}
static bool isNum(const protocol::Json &j, uint16_t t) {
  return kindIs(j, t, protocol::JsonKind::Number);
}
static bool numIs(const protocol::Json &j, uint16_t t, uint32_t expected) {
  uint32_t v = 0;
  return j.uintValue(t, v) && v == expected;
}
static uint32_t lineFeeds(const Port &port) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < port.out; ++i)
    if (port.tx[i] == '\n')
      ++n;
  return n;
}
// 发送一条请求并服务到完整一行响应；返回是否恰以LF结尾。
static bool roundTrip(HaHost &h, Port &port, protocol::ConfigProtocol &p,
                      uint32_t id, const char *op) {
  port.clearOutput();
  request(port, id, op);
  for (uint16_t i = 0; i < 300; ++i)
    service(p, port, h);
  return port.out > 1 && port.tx[port.out - 1] == '\n';
}

// 1) CDC TX零进展超过3s：中止当前TX、清理会话、通知host取消待重启，
//    之后缓冲中的后续命令照常执行，不再永久卡死。
extern "C" int test_protocol_tx_zero_progress_3s_timeout_recovers_next_command() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  CHECK(protocol::ConfigProtocol::kTxTimeoutUs == 3000000);
  h.now = 1000000;
  service(p, port, h, false); // 空读：建立在线会话（session_resets=1）。
  port.write_limit = 0;       // USB FIFO完全不接收：零进展。
  request(port, 1, "get_config");
  request(port, 2, "get_status");
  const uint32_t t0 = h.now;
  service(p, port, h, false); // 派发#1，响应排队，进度时间戳=t0。
  CHECK(p.stats().requests == 1 && port.out == 0 && p.stats().tx_timeouts == 0);
  // 背压期间不执行下一条缓冲请求，也不提前超时。
  for (uint32_t i = 1; i <= 50; ++i) {
    h.now = t0 + i * 50000;
    service(p, port, h, false);
  }
  CHECK(h.now == t0 + 2500000 && p.stats().requests == 1 && port.out == 0);
  CHECK(p.stats().tx_timeouts == 0 && h.reboot_calls == 0);
  h.now = t0 + protocol::ConfigProtocol::kTxTimeoutUs - 1;
  service(p, port, h, false);
  CHECK(p.stats().tx_timeouts == 0 && h.reboot_calls == 0);
  h.now = t0 + protocol::ConfigProtocol::kTxTimeoutUs; // 恰好3,000,000us。
  service(p, port, h, false);
  CHECK(p.stats().tx_timeouts == 1 && p.stats().session_resets == 2);
  CHECK(h.reboot_calls == 1 && !h.last_delivered && h.last_reboot_now == h.now &&
        h.reboot_delivered_calls == 0);
  CHECK(port.out == 0 && h.apply_calls == 0);
  // USB恢复：缓冲中的#2被执行，#1的旧响应被丢弃且不留残余分隔符。
  port.write_limit = 64;
  for (uint16_t i = 0; i < 300; ++i)
    service(p, port, h);
  CHECK(port.out > 0 && port.tx[0] == '{');
  CHECK(contains(port.tx, "\"id\":2,\"ok\":true") &&
        contains(port.tx, "\"physical_mask\":129"));
  CHECK(!contains(port.tx, "\"id\":1,") && !contains(port.tx, "runtime_module1"));
  CHECK(lineFeeds(port) == 1 && port.tx[port.out - 1] == '\n');
  CHECK(p.stats().requests == 2 && p.stats().tx_timeouts == 1 &&
        h.reboot_calls == 1);
  // 之后的新命令继续正常工作。
  CHECK(roundTrip(h, port, p, 3, "get_config"));
  CHECK(contains(port.tx, "\"id\":3,\"ok\":true"));
  return 0;
}

// 已经有部分前缀进入FIFO后卡死：超时后下一条响应前必须先补LF，
// 使主机把残缺前缀当作独立坏行丢弃，而不是与新响应拼成一行。
extern "C" int test_protocol_tx_partial_prefix_stall_closes_line_before_next_response() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  h.now = 2000000;
  service(p, port, h, false);
  request(port, 1, "get_config");
  request(port, 2, "get_status");
  port.write_limit = 64;
  service(p, port, h, false); // 派发#1。
  service(p, port, h, false); // 写出前64字节。
  CHECK(port.out == 64 && port.tx[0] == '{');
  const uint32_t progress = h.now;
  port.write_limit = 0;
  h.now = progress + protocol::ConfigProtocol::kTxTimeoutUs - 1;
  service(p, port, h, false);
  CHECK(p.stats().tx_timeouts == 0 && port.out == 64);
  h.now = progress + protocol::ConfigProtocol::kTxTimeoutUs;
  service(p, port, h, false);
  CHECK(p.stats().tx_timeouts == 1 && h.reboot_calls == 1 && !h.last_delivered);
  port.write_limit = 64;
  for (uint16_t i = 0; i < 400; ++i)
    service(p, port, h);
  CHECK(port.tx[63] != '\n'); // 前缀原样，没有被改写。
  CHECK(port.tx[64] == '\n'); // 残缺行被分隔符结束。
  CHECK(port.tx[65] == '{' && contains(port.tx + 65, "\"id\":2,\"ok\":true"));
  CHECK(lineFeeds(port) == 2 && port.tx[port.out - 1] == '\n');
  return 0;
}

// 待重启的响应本身卡死：协议层必须通知host取消重启，host不得被留在
// "已排队重启"状态；之后主机命令仍可处理，且不会补发过期的重启响应。
extern "C" int test_protocol_tx_stall_cancels_pending_reboot_notification() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  h.boot_ok = true;
  h.reboot_ready = true;
  h.now = 5000000;
  service(p, port, h, false);
  port.write_limit = 0;
  request(port, 1, "enter_bootloader", "{\"expected_revision\":1}");
  service(p, port, h, false); // 派发：pending_reboot_。
  CHECK(p.stats().requests == 1 && h.reboot_calls == 0 && port.out == 0);
  h.now += 1000;
  service(p, port, h, false); // rebootReady：模式响应入TX，进度时间戳=此刻。
  CHECK(h.reboot_calls == 0);
  const uint32_t queued = h.now;
  h.now = queued + 2000000;
  service(p, port, h, false);
  CHECK(h.reboot_calls == 0 && p.stats().tx_timeouts == 0 && port.out == 0);
  h.now = queued + protocol::ConfigProtocol::kTxTimeoutUs;
  service(p, port, h, false);
  CHECK(p.stats().tx_timeouts == 1);
  CHECK(h.reboot_calls == 1 && !h.last_delivered && h.reboot_delivered_calls == 0 &&
        h.last_reboot_now == h.now);
  // 失败后：不再有等待发送完成的重启状态，后续命令正常，host不再被通知"已送达"。
  h.boot_ok = false;
  port.write_limit = 64;
  CHECK(roundTrip(h, port, p, 2, "get_status"));
  CHECK(contains(port.tx, "\"id\":2,\"ok\":true") &&
        !contains(port.tx, "\"reboot_ready\""));
  for (uint16_t i = 0; i < 100; ++i)
    service(p, port, h);
  CHECK(h.reboot_calls == 1 && h.reboot_delivered_calls == 0);
  return 0;
}

// 2a) get_status新增字段：存在、JSON类型正确、整行(含LF)有界。
extern "C" int test_protocol_get_status_ha_fields_types_and_line_bound() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  using protocol::JsonKind;
  // 未知闪存容量：flash_bytes为null而不是0，flash_ok为布尔。
  CHECK(roundTrip(h, port, p, 1, "get_status"));
  CHECK(lineFeeds(port) == 1 && port.out <= 4096);
  protocol::Json j;
  CHECK(j.parse(port.tx, static_cast<uint16_t>(port.out - 1)));
  uint16_t r = j.field(0, "result");
  CHECK(kindIs(j, r, JsonKind::Object));
  CHECK(kindIs(j, j.field(r, "flash_bytes"), JsonKind::Null));
  CHECK(kindIs(j, j.field(r, "flash_ok"), JsonKind::False));
  CHECK(numIs(j, j.field(r, "app_recoveries"), 0) &&
        numIs(j, j.field(r, "core0_max_us"), 0) &&
        numIs(j, j.field(r, "sensor_fault_mask"), 0));
  // 典型值：4MiB闪存、若干次恢复。
  h.flash_bytes = 4194304;
  h.flash_ok = true;
  h.recoveries = 3;
  h.core0 = 1234;
  h.sensor_mask = 0x0f;
  CHECK(roundTrip(h, port, p, 2, "get_status"));
  CHECK(contains(port.tx, "\"flash_bytes\":4194304,\"flash_ok\":true,"
                          "\"app_recoveries\":3,\"core0_max_us\":1234,"
                          "\"sensor_fault_mask\":15}"));
  CHECK(j.parse(port.tx, static_cast<uint16_t>(port.out - 1)));
  r = j.field(0, "result");
  CHECK(numIs(j, j.field(r, "flash_bytes"), 4194304) &&
        kindIs(j, j.field(r, "flash_ok"), JsonKind::True) &&
        numIs(j, j.field(r, "app_recoveries"), 3) &&
        numIs(j, j.field(r, "core0_max_us"), 1234) &&
        numIs(j, j.field(r, "sensor_fault_mask"), 15));
  // 极端：全部32位计数/最大id/最大revision。
  h.flash_bytes = h.recoveries = h.core0 = h.saved = UINT32_MAX;
  h.sensor_mask = 255;
  CHECK(roundTrip(h, port, p, UINT32_MAX, "get_status"));
  CHECK(lineFeeds(port) == 1 && port.out <= 4096);
  CHECK(contains(port.tx, "\"id\":4294967295,\"ok\":true") &&
        !contains(port.tx, "RESPONSE_TOO_LARGE"));
  CHECK(j.parse(port.tx, static_cast<uint16_t>(port.out - 1)));
  r = j.field(0, "result");
  CHECK(numIs(j, j.field(r, "flash_bytes"), UINT32_MAX) &&
        numIs(j, j.field(r, "app_recoveries"), UINT32_MAX) &&
        numIs(j, j.field(r, "core0_max_us"), UINT32_MAX) &&
        numIs(j, j.field(r, "sensor_fault_mask"), 255));
  CHECK(isBool(j, j.field(r, "flash_ok")) && isBool(j, j.field(r, "applying")) &&
        isNum(j, j.field(r, "physical_mask")));
  return 0;
}

static void fillModerateSnapshot(HaHost &h) {
  auto &s = h.snapshot;
  s.revision = 5;
  s.hall.valid = s.hall.active = true;
  s.hall.signal = 0.5f;
  s.calibration.job_id = 77;
  s.calibration.fail_reason = hall::CalibrationFailReason::SampleGap;
  for (uint8_t i = 0; i < 2; ++i) {
    auto &st = s.knob_stats[i];
    st.crc_errors = 7u + i;
    st.transport_errors = 8u + i;
    st.strong_field = 9u + i;
    st.weak_field = 10u + i;
    st.loss_of_track = 11u + i;
    st.ambiguous = 12u + i;
    st.gaps = 13u + i;
  }
  h.routing.owners[0] = 1;
  h.routing.owners[1] = 2;
  h.routing.switches[0] = 3;
  h.routing.switches[1] = 4;
  h.routing.queue_full = 5;
  h.routing.hall_superseded = 6;
  h.routing.discarded[0] = 1.5;
  h.routing.discarded_abs[1] = 2.25;
}
static void fillExtremeSnapshot(HaHost &h) {
  auto &s = h.snapshot;
  s.timestamp_us = s.revision = s.epoch = s.telemetry_dropped = UINT32_MAX;
  s.core1_max_service_us = UINT32_MAX;
  s.adc_started = s.ssi_started = true;
  for (auto &v : s.raw.raw)
    v = 65535;
  s.hall.valid = s.hall.active = true;
  s.hall.quality = static_cast<hall::Quality>(255);
  // JsonWriter::real的定点范围是±1e6；信号路径只允许在范围内取极端值。
  s.hall.mm = -999999.0f;
  s.hall.p = 999999.0f;
  s.hall.output = -999999.0f;
  s.hall.signal = 999999.0f;
  s.hall_stats.samples = s.hall_stats.queue_full = UINT32_MAX;
  s.adc_stats.attempts = s.adc_stats.errors = s.adc_stats.deadline_misses =
      UINT32_MAX;
  s.adc_stats.max_interval_us = s.adc_stats.max_span_us =
      s.adc_stats.max_service_us = UINT32_MAX;
  s.adc_stats.skipped_periods = s.adc_stats.max_lateness_us = UINT32_MAX;
  auto &c = s.calibration;
  c.job_id = UINT32_MAX;
  c.stage = static_cast<hall::CalibrationStage>(255);
  c.error = static_cast<hall::CalibrationError>(255);
  c.collected = c.required = 65535;
  c.next_reference = c.nodes = 255;
  c.sweep_segments = UINT32_MAX;
  c.sweep_left = c.sweep_right = true;
  c.fail_reason = static_cast<hall::CalibrationFailReason>(255);
  for (uint8_t i = 0; i < 2; ++i) {
    auto &k = s.knobs[i];
    k.valid = k.active = k.enabled = true;
    k.axis = knobs::Axis::Y;
    k.raw_angle = 65535;
    k.quality = static_cast<knobs::Quality>(255);
    // 有限极值走指数形式；非有限值必须写成合法JSON数字0。
    k.raw_turns = i ? -1.7e308 : 1.7e308;
    k.scaled_turns = i ? __builtin_nan("") : __builtin_inf();
    auto &st = s.knob_stats[i];
    st.crc_errors = st.transport_errors = st.strong_field = st.weak_field =
        UINT32_MAX;
    st.loss_of_track = st.ambiguous = st.gaps = UINT32_MAX;
    s.push[i].raw_gpio = s.push[i].ssi_push = s.push[i].filtered_down = true;
    h.routing.owners[i] = 255;
    h.routing.switches[i] = UINT32_MAX;
    h.routing.discarded[i] = i ? -1.7e308 : 1.7e308;
    h.routing.discarded_abs[i] = 1.7e308;
  }
  h.routing.queue_full = h.routing.hall_superseded = UINT32_MAX;
  h.device.calibration_generation = UINT32_MAX;
  h.device.calibration.valid = true;
  h.saved = UINT32_MAX;
}
// 2b) get_motion新增字段在合法JSON中存在且类型正确；极端值整行不超4096。
static bool motionTypesOk(const protocol::Json &j) {
  using protocol::JsonKind;
  const uint16_t r = j.field(0, "result");
  if (!kindIs(j, r, JsonKind::Object))
    return false;
  const uint16_t cal = j.field(r, "calibration"), hall_ = j.field(r, "hall"),
                 knobs_ = j.field(r, "knobs"), routing = j.field(r, "routing");
  if (!kindIs(j, cal, JsonKind::Object) || !isNum(j, j.field(cal, "fail_reason")) ||
      !isNum(j, j.field(cal, "job_id")))
    return false;
  if (!kindIs(j, hall_, JsonKind::Object) || !isNum(j, j.field(hall_, "signal")) ||
      !isNum(j, j.field(hall_, "mm")))
    return false;
  if (!kindIs(j, knobs_, JsonKind::Array) || j.count(knobs_) != 2)
    return false;
  uint16_t knob = knobs_ + 1;
  for (uint8_t i = 0; i < 2; ++i) {
    static const char *const counters[] = {
        "crc_errors",    "transport_errors", "strong_field", "weak_field",
        "loss_of_track", "ambiguous",        "gaps"};
    if (!kindIs(j, knob, JsonKind::Object))
      return false;
    for (const char *name : counters)
      if (!isNum(j, j.field(knob, name)))
        return false;
    if (!isNum(j, j.field(knob, "raw_turns")) ||
        !isNum(j, j.field(knob, "scaled_turns")) ||
        !isBool(j, j.field(knob, "raw_push")) ||
        !isBool(j, j.field(knob, "filtered_push")))
      return false;
    knob = j[knob].next;
  }
  if (!kindIs(j, routing, JsonKind::Object))
    return false;
  static const char *const pairs[] = {"owners", "switches", "discarded",
                                      "discarded_abs"};
  for (const char *name : pairs) {
    const uint16_t arr = j.field(routing, name);
    if (!kindIs(j, arr, JsonKind::Array) || j.count(arr) != 2 ||
        !isNum(j, arr + 1) || !isNum(j, j[arr + 1].next))
      return false;
  }
  return isNum(j, j.field(routing, "queue_full")) &&
         isNum(j, j.field(routing, "hall_superseded"));
}
extern "C" int test_protocol_get_motion_ha_fields_typed_values() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  fillModerateSnapshot(h);
  CHECK(roundTrip(h, port, p, 1, "get_motion"));
  CHECK(lineFeeds(port) == 1 && port.out <= 4096 &&
        !contains(port.tx, "RESPONSE_TOO_LARGE"));
  protocol::Json j;
  CHECK(j.parse(port.tx, static_cast<uint16_t>(port.out - 1)));
  CHECK(motionTypesOk(j));
  CHECK(contains(port.tx, "\"fail_reason\":3}") &&
        contains(port.tx, "\"signal\":0.500000}"));
  CHECK(contains(port.tx, "\"crc_errors\":7,\"transport_errors\":8,") &&
        contains(port.tx, "\"strong_field\":9,\"weak_field\":10,\"loss_of_track\":11,"
                          "\"ambiguous\":12,\"gaps\":13}"));
  CHECK(contains(port.tx, "\"crc_errors\":8,\"transport_errors\":9,") &&
        contains(port.tx, "\"strong_field\":10,\"weak_field\":11,\"loss_of_track\":12,"
                          "\"ambiguous\":13,\"gaps\":14}"));
  CHECK(contains(port.tx, "\"routing\":{\"owners\":[1,2],\"switches\":[3,4],"
                          "\"discarded\":[1.500000,0.000000],"
                          "\"discarded_abs\":[0.000000,2.250000],"
                          "\"queue_full\":5,\"hall_superseded\":6}}"));
  // get_calibration只含校准状态，不含传感器/路由诊断。
  CHECK(roundTrip(h, port, p, 2, "get_calibration"));
  CHECK(contains(port.tx, "\"fail_reason\":3}") && !contains(port.tx, "\"routing\""));
  return 0;
}
extern "C" int test_protocol_get_motion_extreme_values_stay_within_4096_line() {
  HaHost h;
  Port port;
  protocol::ConfigProtocol p;
  fillExtremeSnapshot(h);
  CHECK(roundTrip(h, port, p, UINT32_MAX, "get_motion"));
  // 行内恰有一个LF，且含LF总长严格不超过4096；不是降级的RESPONSE_TOO_LARGE错误。
  CHECK(lineFeeds(port) == 1 && port.out <= 4096);
  CHECK(!contains(port.tx, "RESPONSE_TOO_LARGE") &&
        contains(port.tx, "\"id\":4294967295,\"ok\":true"));
  // 确认真的写入了极端值（防止测试空转）。
  CHECK(port.out > 1500);
  CHECK(contains(port.tx, "\"fail_reason\":255}") &&
        contains(port.tx, "\"signal\":999999.000000}") &&
        contains(port.tx, "\"owners\":[255,255]") &&
        contains(port.tx, "\"switches\":[4294967295,4294967295]") &&
        contains(port.tx, "\"crc_errors\":4294967295"));
  // 非有限/超定点范围的遥测被安全表示：JSON里不得出现inf/nan。
  CHECK(!contains(port.tx, "inf") && !contains(port.tx, "nan") &&
        !contains(port.tx, "Inf") && !contains(port.tx, "NaN"));
  protocol::Json j;
  CHECK(j.parse(port.tx, static_cast<uint16_t>(port.out - 1)));
  CHECK(motionTypesOk(j));
  // 极端状态之后协议仍可继续服务。
  CHECK(roundTrip(h, port, p, 2, "get_status"));
  CHECK(contains(port.tx, "\"id\":2,\"ok\":true"));
  return 0;
}
