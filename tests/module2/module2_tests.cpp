#include "hall/HallModule.h"
#include "hall/HallSampler.h"
#ifdef HALL_SIMULATE_RP2040_ADC
#include "hall/HallAdcRp2040.h"
#endif
#include <stddef.h>
using namespace fluxrail::hall;

// 原始模块.cpp以ARM指令执行。这里只生成合成输入和最小freestanding运行时。
extern "C" void *memset(void *dst, int value, size_t count) {
  auto p = static_cast<unsigned char *>(dst);
  for (size_t i = 0; i < count; ++i)
    p[i] = static_cast<unsigned char>(value);
  return dst;
}
extern "C" void *memcpy(void *dst, const void *src, size_t count) {
  auto p = static_cast<unsigned char *>(dst);
  auto q = static_cast<const unsigned char *>(src);
  for (size_t i = 0; i < count; ++i) {
    p[i] = q[i];
  }
  return dst;
}
void operator delete(void *) noexcept {}
void operator delete(void *, size_t) noexcept {}
extern "C" void __cxa_pure_virtual() {
  for (;;) {
  }
}
volatile uint32_t checks = 0;
extern "C" const uint32_t hall_layout[6] = {
    sizeof(Sample),     sizeof(Estimate),     sizeof(Calibration),
    sizeof(HallModule), sizeof(HallPosition), sizeof(HallCalibration)};
static_assert(sizeof(CalibrationStatus) == 20);
static_assert(offsetof(CalibrationStatus, sweep_segments) == 12);
static_assert(offsetof(CalibrationStatus, sweep_right) == 17);
#define CHECK(x)                                                               \
  do {                                                                         \
    ++checks;                                                                  \
    if (!(x))                                                                  \
      return __LINE__;                                                         \
  } while (0)
static bool near(float a, float b, float eps = 0.08f) {
  return magnitude(a - b) < eps;
}
static Calibration fixture() {
  Calibration c{};
  c.valid = true;
  c.left_mm = -41;
  c.right_mm = 39;
  c.node_count = 7;
  const float positions[7] = {-41, kSensorMm[0],        kSensorMm[0] * 0.5f,
                              0,   kSensorMm[2] * 0.5f, kSensorMm[2],
                              39};
  c.polarity[1] = -1;
  for (uint8_t i = 0; i < 3; ++i) {
    c.baseline[i] = 2048;
    c.baseline_noise[i] = 0.3f;
  }
  for (uint8_t j = 0; j < 7; ++j) {
    c.nodes[j].mm = positions[j];
    for (uint8_t i = 0; i < 3; ++i) {
      c.nodes[j].response[i] =
          100 + 900 * clamp(1 - magnitude(positions[j] - kSensorMm[i]) / 33.75f,
                            0, 1);
      c.nodes[j].noise[i] = 0.5f;
    }
  }
  c.noise_mm = 0.02f;
  c.sweep_left = true;
  c.sweep_right = true;
  c.sweep_segments = 63;
  return c;
}
static Sample at(float mm, const Calibration &c, uint32_t seq, uint32_t time) {
  Sample s{};
  s.sequence = seq;
  s.timestamp_us = time;
  uint8_t j = 0;
  while (j + 2 < c.node_count && mm > c.nodes[j + 1].mm)
    ++j;
  const Node &a = c.nodes[j], &b = c.nodes[j + 1];
  const float t = clamp((mm - a.mm) / (b.mm - a.mm), 0, 1);
  for (uint8_t i = 0; i < 3; ++i) {
    const float r = a.response[i] + t * (b.response[i] - a.response[i]);
    s.raw[i] = static_cast<uint16_t>(c.baseline[i] +
                                     r / (c.polarity[i] * c.gain[i]) + 0.5f);
  }
  return s;
}
static Settings enabled() {
  Settings s{};
  s.enabled = true;
  s.quiet_tau_us = 0;
  return s;
}

extern "C" int test_absolute_return_endpoints_gain_invert() {
  auto c = fixture();
  CHECK(validateCalibration(c));
  HallPosition p;
  auto settings = enabled();
  CHECK(p.apply(settings, 13, 21));
  CHECK(p.load(c));
  uint32_t seq = 0, time = 0;
  for (int pass = 0; pass < 3; ++pass)
    for (int i = 0; i <= 320; ++i) {
      const float mm = pass % 2 ? 39 - i * 0.25f : -41 + i * 0.25f;
      auto e = p.process(at(mm, c, seq++, time += 1000));
      CHECK(e.valid);
      CHECK(near(e.mm, mm));
      CHECK(near(e.p, (mm + 41) / 80, 0.001f));
      CHECK(e.revision == 13 && e.epoch == 21);
    }
  auto left = p.process(at(-41, c, seq++, time += 1000));
  CHECK(near(left.mm, -41));
  CHECK(near(left.p, 0));
  auto right = p.process(at(39, c, seq++, time += 1000));
  CHECK(near(right.mm, 39));
  CHECK(near(right.p, 1));
  // centroid被传感器中心限制，最终标定mm仍能覆盖外侧实测端点。
  CHECK(left.mm < kSensorMm[0]);
  CHECK(right.mm > kSensorMm[2]);
  settings.invert = true;
  settings.center_gain = 2;
  settings.range_min = 0.2f;
  settings.range_max = 0.8f;
  CHECK(p.apply(settings, 14, 22));
  CHECK(near(p.process(at(-41, c, seq++, time += 1000)).output, 0.8f, 0.001f));
  CHECK(near(p.process(at(39, c, seq++, time += 1000)).output, 0.2f, 0.001f));
  settings.center_gain = 0.5f;
  CHECK(p.apply(settings, 15, 23));
  CHECK(near(p.process(at(-41, c, seq++, time += 1000)).output, 0.65f, 0.001f));
  return 0;
}
extern "C" int test_failure_reentry_and_parameter_atomicity() {
  auto c = fixture();
  HallPosition p;
  auto settings = enabled();
  CHECK(p.apply(settings, 3, 4));
  CHECK(p.load(c));
  CHECK(p.process(at(12, c, 0, 1000)).valid);
  Sample absent{};
  for (auto &r : absent.raw)
    r = 2048;
  absent.timestamp_us = 2000;
  auto e = p.process(absent);
  CHECK(!e.valid && e.quality == Quality::WeakField);
  CHECK(near(e.mm, 12));
  auto saturation = at(10, c, 2, 3000);
  saturation.raw[1] = 4095;
  CHECK(p.process(saturation).quality == Quality::Saturated);
  auto hardware = at(10, c, 3, 4000);
  hardware.ok = false;
  CHECK(p.process(hardware).quality == Quality::SamplingError);
  auto off = at(10, c, 4, 5000);
  off.raw[0] = 4000;
  CHECK(p.process(off).quality == Quality::OffCurve);
  e = p.process(at(-30, c, 5, 6000));
  CHECK(e.valid && near(e.mm, -30) && !e.active);
  auto bad = settings;
  bad.center_gain = 0;
  CHECK(!p.apply(bad, 999, 999));
  CHECK(p.process(at(-30, c, 6, 7000)).revision == 3);
  bad = settings;
  bad.range_max = bad.range_min;
  CHECK(!validateSettings(bad));
  bad = settings;
  bad.fast_speed_mm_s = __builtin_nanf("");
  CHECK(!validateSettings(bad));
  auto corrupted = c;
  corrupted.nodes[2].response[0] = __builtin_nanf("");
  CHECK(!p.load(corrupted));
  CHECK(p.process(at(25, c, 7, 8000)).valid);
  settings.enabled = false;
  CHECK(p.apply(settings, 4, 5));
  e = p.process(at(25, c, 8, 9000));
  CHECK(!e.valid && !e.active && e.quality == Quality::Disabled);
  return 0;
}
extern "C" int test_activity_slow_motion_filter_dt_wrap_reverse() {
  auto c = fixture();
  auto s = enabled();
  s.quiet_tau_us = 1500;
  HallPosition p;
  CHECK(p.load(c));
  CHECK(p.apply(s, 1, 1));
  uint32_t time = 0xfffff000u, seq = 0;
  CHECK(!p.process(at(0, c, seq++, time)).active);
  bool slow_active = false;
  for (int i = 1; i <= 100; ++i) {
    auto e = p.process(at(i * 0.01f, c, seq++, time += 1000));
    CHECK(e.valid);
    if (e.active)
      slow_active = true;
  }
  CHECK(slow_active);
  auto moved = p.process(at(30, c, seq++, time += 1000));
  CHECK(near(moved.mm, 30));
  auto reverse = p.process(at(-30, c, seq++, time += 1000));
  CHECK(near(reverse.mm, -30));
  for (int i = 0; i < 30; ++i)
    CHECK(!p.process(at(-30, c, seq++, time += 1000)).active || i < 10);
  auto reentry = p.process(at(25, c, seq++, time += 20000));
  CHECK(near(reentry.mm, 25) && !reentry.active);
  // 相同输入但gain不同，活动门槛应在mm域完全一致。
  HallPosition a, b;
  s.center_gain = 0.5f;
  CHECK(a.load(c));
  CHECK(a.apply(s, 1, 1));
  s.center_gain = 4;
  CHECK(b.load(c));
  CHECK(b.apply(s, 1, 1));
  for (int i = 0; i < 200; ++i) {
    auto input = at(-10 + i * 0.04f, c, i, i * 1000);
    CHECK(a.process(input).active == b.process(input).active);
  }
  return 0;
}
extern "C" int test_saved_calibration_rejection_ambiguity() {
  auto c = fixture();
  CHECK(validateCalibration(c));
  auto bad = c;
  bad.version = 99;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.sweep_segments = 31;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.nodes[1].mm = bad.nodes[0].mm;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.node_count = 18;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.node_count = 0;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.left_mm = -30;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.nodes[2].noise[0] = 81;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.gain[0] = 0;
  CHECK(!validateCalibration(bad));
  bad = c;
  bad.polarity[2] = 0;
  CHECK(!validateCalibration(bad));
  bad = c;
  for (uint8_t i = 0; i < 3; ++i)
    bad.nodes[5].response[i] = bad.nodes[1].response[i];
  CHECK(!validateCalibration(bad));
  CHECK(project(bad.nodes[1].response, bad).ambiguous);
  // 开机复用直接load得到有效当前位置，不需要空场/重新扫描。
  HallPosition p;
  CHECK(p.load(c));
  CHECK(p.apply(enabled(), 8, 9));
  CHECK(p.process(at(20, c, 1, 1000)).valid);
  return 0;
}
struct CalibrationFeed {
  uint32_t seq = 0, time = 0;
  template <class Job> void capture(Job &job, Sample sample, uint16_t count) {
    for (uint16_t i = 0; i < count; ++i) {
      sample.sequence = seq++;
      sample.timestamp_us = time += 1000;
      job.sample(sample);
    }
  }
};
static bool startJob(HallCalibration &job, uint32_t time,
                     const Calibration &c) {
  return job.start(1, time, true, c.left_mm, c.right_mm);
}
static bool startJob(HallModule &module, uint32_t time, const Calibration &c) {
  return module.startCalibration(1, time, true, c.left_mm, c.right_mm);
}
template <class Job>
static bool prepare(Job &job, CalibrationFeed &feed, const Calibration &c,
                    bool check_map = true) {
  if (!startJob(job, feed.time, c))
    return false;
  Sample empty{};
  for (uint8_t i = 0; i < 3; ++i)
    empty.raw[i] = static_cast<uint16_t>(c.baseline[i]);
  feed.capture(job, empty, 256);
  for (uint8_t i = 0; i < 3; ++i) {
    if (!job.captureReference(i, feed.time))
      return false;
    feed.capture(job, at(kSensorMm[i], c, 0, 0), 128);
  }
  for (uint8_t j = 0; j < c.node_count; ++j) {
    if (!job.captureNode(c.nodes[j].mm, feed.time))
      return false;
    feed.capture(job, at(c.nodes[j].mm, c, 0, 0), 128);
  }
  if (!job.beginSweep(feed.time))
    return false;
  if (check_map)
    feed.capture(job, at(c.left_mm, c, 0, 0), (c.node_count - 1) * 5);
  return true;
}
extern "C" int test_async_calibration_success_and_reuse() {
  auto c = fixture();
  HallCalibration job;
  CalibrationFeed feed;
  CHECK(prepare(job, feed, c));
  CHECK(job.status().stage == CalibrationStage::Sweep);
  // 等待10ms以上开始扫，不应把前一静止采样当缺采。
  feed.time += 50000;
  for (int i = 0; i <= 320; ++i)
    feed.capture(job, at(-41 + i * 0.25f, c, 0, 0), 1);
  CHECK(job.finishSweep(feed.time));
  CHECK(job.status().stage == CalibrationStage::Completed);
  CHECK(validateCalibration(job.candidate()));
  CHECK(job.candidate().polarity[1] == -1);
  CHECK(near(job.candidate().left_mm, -41));
  CHECK(near(job.candidate().right_mm, 39));
  HallPosition p;
  CHECK(p.load(job.candidate()));
  CHECK(p.apply(enabled(), 1, 1));
  for (int i = 0; i <= 80; ++i)
    CHECK(near(p.process(at(-41 + i, c, i, i * 1000)).mm, -41 + i));
  return 0;
}
extern "C" int test_calibration_cancel_timeout_noise_coverage_keeps_old() {
  auto c = fixture();
  HallModule module;
  CHECK(module.apply(enabled(), 1));
  CHECK(module.load(c));
  CHECK(module.startCalibration(11, 0, true, -41, 39));
  module.cancelCalibration();
  CHECK(module.calibrationStatus().stage == CalibrationStage::Cancelled);
  CHECK(module.calibration().valid);
  CHECK(near(module.calibration().nodes[1].mm, kSensorMm[0]));
  CHECK(module.startCalibration(12, 0xffff0000u, true, -41, 39));
  module.tick(0xffff0000u + 180000000u);
  CHECK(module.calibrationStatus().error == CalibrationError::Timeout);
  CHECK(module.calibration().valid);
  CHECK(!module.startCalibration(13, 0, false, -41, 39));
  CHECK(module.calibrationStatus().error == CalibrationError::MagnetNotRemoved);
  CHECK(module.startCalibration(14, 0, true, -41, 39));
  for (uint32_t i = 0; i < 256; ++i) {
    Sample s{};
    for (auto &r : s.raw)
      r = i % 2 ? 2010 : 2090;
    s.sequence = i;
    s.timestamp_us = i * 1000;
    module.sample(s);
  }
  CHECK(module.calibrationStatus().error == CalibrationError::Noisy);
  CHECK(module.calibration().valid);
  CalibrationFeed feed;
  CHECK(prepare(module, feed, c));
  feed.capture(module, at(-41, c, 0, 0), 1);
  CHECK(!module.finishSweep(feed.time));
  CHECK(module.calibrationStatus().error == CalibrationError::MissingCoverage);
  CHECK(module.calibrationStatus().stage == CalibrationStage::Sweep);
  CHECK(module.calibration().valid);
  module.cancelCalibration();
  CHECK(module.startCalibration(15, 0, true, -41, 39));
  Sample clipped{};
  clipped.raw[0] = 4095;
  module.sample(clipped);
  CHECK(module.calibrationStatus().error == CalibrationError::Saturated);
  CHECK(module.startCalibration(16, 0, true, -41, 39));
  Sample ok{};
  for (auto &r : ok.raw)
    r = 2048;
  ok.sequence = 1;
  ok.timestamp_us = 1000;
  module.sample(ok);
  ok.sequence = 3;
  ok.timestamp_us = 2000;
  module.sample(ok);
  CHECK(module.calibrationStatus().error == CalibrationError::SamplingError);
  CHECK(module.calibrationStatus().fail_reason ==
        CalibrationFailReason::SequenceGap);
  CHECK(module.calibration().baseline[0] == 2048);
  return 0;
}
extern "C" int test_module_calibration_success_atomic_application() {
  auto old = fixture(), changed = fixture();
  for (auto &baseline : changed.baseline)
    baseline += 10;
  changed.gain[0] = 1.25f;
  changed.gain[1] = 0.8f;
  changed.gain[2] = 1.1f;
  HallModule module;
  CHECK(module.apply(enabled(), 1));
  CHECK(module.load(old));
  CalibrationFeed feed;
  CHECK(prepare(module, feed, changed));
  CHECK(module.calibration().baseline[0] == 2048); // 候选不污染旧有效快照。
  for (int i = 0; i <= 320; ++i)
    feed.capture(module, at(-41 + i * 0.25f, changed, 0, 0), 1);
  CHECK(module.finishSweep(feed.time));
  CHECK(module.calibrationStatus().stage == CalibrationStage::Completed);
  CHECK(module.calibration().baseline[0] == 2048); // 完成命令仍等下一采样边界。
  feed.capture(module, at(20, changed, 0, 0), 1);
  CHECK(module.calibration().baseline[0] == 2058);
  CHECK(validateCalibration(module.calibration()));
  CHECK(module.resume(1));
  feed.capture(module, at(20, changed, 0, 0), 1);
  Estimate e;
  CHECK(module.tryTake(e));
  CHECK(e.valid && near(e.mm, 20));
  CHECK(!e.active); // 校准恢复不发旧活动/相对历史。
  return 0;
}
extern "C" int test_module_queue_recovery_revision_calibration_suppression() {
  auto c = fixture();
  HallModule m;
  CHECK(m.apply(enabled(), 7));
  CHECK(m.load(c));
  CHECK(m.resume(10));
  for (uint32_t i = 0; i < 65; ++i)
    m.sample(at(i % 2 ? 30 : -30, c, i, i * 1000));
  CHECK(m.paused() && m.recoveryNeeded());
  CHECK(m.statistics().queue_full == 1);
  CHECK(!m.latest().valid);
  Estimate suppressed;
  CHECK(!m.tryTake(suppressed));
  CHECK(m.discardPaused() == 64);
  CHECK(m.resume(11, 64));
  CHECK(m.statistics().recovery_discarded == 64);
  m.sample(at(12, c, 65, 65000));
  Estimate e;
  CHECK(m.tryTake(e));
  CHECK(e.valid && near(e.mm, 12) && e.epoch == 11 && e.revision == 7 &&
        !e.active);
  CHECK(!m.tryTake(e));
  CHECK(!m.apply(enabled(), 8));
  m.pause();
  CHECK(m.apply(enabled(), 8));
  CHECK(!m.resume(11));
  CHECK(m.resume(12));
  CHECK(!m.startCalibration(33, 66000, true, -41, 39));
  m.pause();
  CHECK(m.discardPaused() == 0);
  CHECK(m.startCalibration(33, 66000, true, -41, 39));
  CHECK(m.resume(13));
  Sample empty{};
  for (auto &r : empty.raw)
    r = 2048;
  empty.sequence = 66;
  empty.timestamp_us = 66000;
  m.sample(empty);
  CHECK(m.tryTake(e));
  CHECK(!e.valid && e.quality == Quality::Calibrating);
  m.cancelCalibration();
  m.sample(at(-25, c, 67, 67000));
  CHECK(m.tryTake(e));
  CHECK(e.valid && near(e.mm, -25) && e.revision == 8 && e.epoch == 13 &&
        !e.active);
  CHECK(m.statistics().samples == 68);
  return 0;
}
struct FakeAdc : AdcReader {
  uint32_t clock = 0, delay = 4, calls = 0;
  int failed = -1;
  bool bad_raw = false;
  uint32_t nowUs() const override { return clock; }
  bool read12(uint8_t channel, uint16_t &raw) override {
    ++calls;
    clock += delay;
    raw = bad_raw ? 6000 : 2000 + channel;
    return failed != channel;
  }
};
extern "C" int test_sampler_fixed_phase_under_jitter_and_stall() {
  HallSampler sampler;
  FakeAdc adc;
  Sample sample;
  const uint32_t start = 0xffff0000u;
  uint32_t count = 0;
  // 500us调用门槛加92us抖动：旧版每两次调用才采一次，约844.6Hz。
  for (uint32_t dt = 0; dt < 1000000; dt += 592) {
    adc.clock = start + dt;
    if (sampler.poll(adc.clock, adc, sample)) ++count;
  }
  CHECK(count == 1000); // 包含回绕，迟到不能逐次推迟后续deadline。
  adc.clock = start + 1010350;
  CHECK(sampler.poll(adc.clock, adc, sample));
  const uint32_t calls = adc.calls;
  CHECK(sampler.statistics().skipped_periods == 10);
  CHECK(sampler.statistics().max_lateness_us == 10350);
  CHECK(!sampler.poll(start + 1010350, adc, sample));
  CHECK(adc.calls == calls); // 长停顿只采当前一次，禁止补历史样本。
  adc.clock = start + 1011000;
  CHECK(sampler.poll(adc.clock, adc, sample));
  return 0;
}
extern "C" int test_sampler_budget_cadence_errors_timestamp_wrap() {
  HallSampler sampler;
  FakeAdc adc;
  Sample sample;
  adc.clock = 0xfffffff8u;
  CHECK(sampler.poll(adc.clock, adc, sample));
  CHECK(sample.ok && sample.sequence == 0 && sample.span_us == 12);
  CHECK(sample.timestamp_us == 0u);
  CHECK(sample.channel_offset_us[2] == 12);
  CHECK(!sampler.poll(100, adc, sample));
  CHECK(adc.calls == 3);
  adc.clock = 992;
  CHECK(sampler.poll(adc.clock, adc, sample));
  CHECK(sample.sequence == 1);
  adc.clock = 5000;
  adc.failed = 1;
  CHECK(sampler.poll(adc.clock, adc, sample));
  CHECK(!sample.ok);
  CHECK(sampler.statistics().errors == 1 &&
        sampler.statistics().deadline_misses == 1);
  adc.clock = 6000;
  adc.failed = -1;
  adc.delay = 100;
  CHECK(sampler.poll(adc.clock, adc, sample));
  CHECK(!sample.ok);
  CHECK(sampler.statistics().max_span_us == 300);
  adc.clock = 7000;
  adc.delay = 4;
  adc.bad_raw = true;
  CHECK(sampler.poll(adc.clock, adc, sample));
  CHECK(!sample.ok);
  CHECK(sampler.statistics().errors == 3);
  CHECK(sampler.statistics().attempts == 5);
  return 0;
}
extern "C" int test_measured_short_travel_and_maximum_nodes() {
  auto c = fixture();
  c.left_mm = -30;
  c.right_mm = 30;
  c.node_count = 9;
  c.sweep_segments = 255;
  const float labels[9] = {
      -30, -25, kSensorMm[0] * 0.5f, -8, 0, 8, kSensorMm[2] * 0.5f, 25, 30};
  for (uint8_t j = 0; j < 9; ++j) {
    c.nodes[j].mm = labels[j];
    for (uint8_t i = 0; i < 3; ++i)
      c.nodes[j].response[i] =
          100 +
          900 * clamp(1 - magnitude(labels[j] - kSensorMm[i]) / 33.75f, 0, 1);
  }
  CHECK(validateCalibration(c));
  HallPosition p;
  CHECK(p.load(c));
  CHECK(p.apply(enabled(), 1, 1));
  CHECK(near(p.process(at(-30, c, 0, 0)).p, 0));
  CHECK(near(p.process(at(30, c, 1, 1000)).p, 1));
  HallCalibration task;
  CHECK(task.start(12, 0, true, -30, 30));
  task.cancel();
  // 17节点边界不越界；保留5个关键位置，以线性三维曲线验证最大容量。
  c = fixture();
  c.node_count = 17;
  c.left_mm = -45;
  c.right_mm = 45;
  c.sweep_segments = 65535;
  const float large[17] = {
      -45, -40, kSensorMm[0],        -28, -23, kSensorMm[0] * 0.5f, -11, -5, 0,
      5,   11,  kSensorMm[2] * 0.5f, 23,  28,  kSensorMm[2],        40,  45};
  for (uint8_t j = 0; j < 17; ++j) {
    c.nodes[j].mm = large[j];
    for (uint8_t i = 0; i < 3; ++i) {
      c.nodes[j].response[i] = 600 + (i + 1) * large[j] * 5;
      c.nodes[j].noise[i] = 0.5f;
    }
  }
  CHECK(validateCalibration(c));
  CHECK(p.load(c));
  for (uint32_t i = 0; i <= 180; ++i)
    CHECK(
        near(p.process(at(-45 + i * 0.5f, c, i, i * 1000)).mm, -45 + i * 0.5f));
  auto malformed = c;
  malformed.node_count = 18;
  CHECK(project(c.nodes[0].response, malformed).ambiguous);
  return 0;
}

extern "C" int
test_calibration_control_cooperative_checks_and_command_timeout() {
  auto c = fixture();
  HallCalibration job;
  CalibrationFeed feed;
  CHECK(prepare(job, feed, c, false));
  CHECK(job.status().stage == CalibrationStage::MapCheck);
  CHECK(job.status().collected == 0 && job.status().required == 30);
  feed.capture(job, at(-41, c, 0, 0), 1);
  CHECK(job.status().collected == 1 &&
        job.status().stage == CalibrationStage::MapCheck);
  CHECK(!job.finishSweep(feed.time));
  feed.capture(job, at(-41, c, 0, 0), 29);
  CHECK(job.status().stage == CalibrationStage::Sweep);
  for (int i = 0; i <= 320; ++i)
    feed.capture(job, at(-41 + i * 0.25f, c, 0, 0), 1);
  CHECK(!job.finishSweep(feed.time + 180000000u));
  CHECK(job.status().error == CalibrationError::Timeout);
  CHECK(job.start(2, 0, true, -41, 39));
  Sample baseline{};
  for (auto &raw : baseline.raw)
    raw = 2048;
  baseline.sequence = 1;
  baseline.timestamp_us = 1000;
  job.sample(baseline);
  job.sample(baseline);
  CHECK(job.status().collected == 1);
  job.cancel();
  CHECK(job.start(3, 0, true, -41, 39));
  feed = {};
  feed.capture(job, baseline, 256);
  CHECK(!job.captureReference(1, feed.time));
  CHECK(job.captureReference(0, feed.time));
  baseline.raw[0] = 2058;
  feed.capture(job, baseline, 128);
  CHECK(job.status().error == CalibrationError::WeakReference);
  CHECK(!job.candidate().valid);
  return 0;
}

// Product scale s=1.0..10.0 is converted once by Web to schema2 gain=s/5.
// Run the actual Hall algorithm for all 91 settings, both orientations.
extern "C" int test_web_sensitivity_scale() {
  const auto c = fixture();
  for (int tenth = 10; tenth <= 100; ++tenth) {
    for (int inverted = 0; inverted < 2; ++inverted) {
      HallPosition p; auto s = enabled();
      s.center_gain = static_cast<float>(tenth) / 50.0f;
      s.invert = inverted != 0;
      CHECK(p.apply(s, 1, 1)); CHECK(p.load(c));
      for (int i = 0; i <= 4; ++i) {
        const auto e = p.process(at(-41 + i * 20, c, i, (i + 1) * 1000));
        CHECK(e.valid); CHECK(near(e.p, i * 0.25f, 0.001f));
        const float oriented = s.invert ? 1 - e.p : e.p;
        const float expected = clamp(0.5f + s.center_gain * (oriented - 0.5f), 0, 1);
        CHECK(near(e.output, expected, 0.001f));
      }
    }
  }
  return 0;
}

static Calibration crossingFixture(float separation, float noise) {
  auto c = fixture();
  const float points[7][kChannels] = {
      {200, 300, 500}, {1000, 300, 500}, {900, 900, 500},
      {430, 730, 500 + separation}, {430, 50, 500 + separation},
      {530, 50, 900 + separation}, {640, 100, 950 + separation}};
  for (uint8_t j = 0; j < c.node_count; ++j)
    for (uint8_t i = 0; i < kChannels; ++i) {
      c.nodes[j].response[i] = points[j][i];
      c.nodes[j].noise[i] = noise;
    }
  return c;
}

extern "C" int test_continuous_calibration_distance_and_noise_ambiguity() {
  const auto crossing = crossingFixture(0, 0.5f);
  CHECK(validateCalibrationStructure(crossing));
  for (uint8_t j = 0; j + 1 < crossing.node_count; ++j)
    for (uint8_t step = 0; step <= 4; ++step) {
      float response[kChannels]{};
      for (uint8_t i = 0; i < kChannels; ++i) {
        const float a = crossing.nodes[j].response[i];
        response[i] = a + step * 0.25f * (crossing.nodes[j + 1].response[i] - a);
      }
      CHECK(!project(response, crossing).ambiguous);
    }
  CHECK(!validateCalibration(crossing));
  CalibrationFeed feed;
  HallCalibration job;
  CHECK(prepare(job, feed, crossing, false));
  CHECK(job.status().stage == CalibrationStage::MapCheck);
  feed.capture(job, at(crossing.left_mm, crossing, 0, 0), 30);
  CHECK(job.status().stage == CalibrationStage::Failed);
  CHECK(job.status().error == CalibrationError::InvalidMap);
  CHECK(job.status().fail_reason == CalibrationFailReason::AmbiguousCurve);

  const float response[kChannels] = {430, 300, 500};
  const auto below_floor = crossingFixture(4, 0.5f);
  CHECK(project(response, below_floor).ambiguous);
  CHECK(!validateCalibration(below_floor));
  const auto distinct = crossingFixture(8, 0.5f);
  CHECK(!project(response, distinct).ambiguous);
  CHECK(validateCalibration(distinct));
  const auto noisy = crossingFixture(8, 2);
  CHECK(validateCalibrationStructure(noisy));
  CHECK(project(response, noisy).ambiguous);
  CHECK(!validateCalibration(noisy));
  const auto separated = crossingFixture(50, 2);
  CHECK(!project(response, separated).ambiguous);
  CHECK(validateCalibration(separated));

  auto parallel = crossing;
  parallel.nodes[3].response[0] = 400;
  parallel.nodes[4].response[0] = 800;
  parallel.nodes[3].response[1] = parallel.nodes[4].response[1] = 304;
  CHECK(!calibrationSegmentsDistinguishable(parallel, 0, 3));
  parallel.nodes[3].response[1] = parallel.nodes[4].response[1] = 306;
  CHECK(calibrationSegmentsDistinguishable(parallel, 0, 3));
  auto fold = crossing;
  fold.nodes[2].response[0] = 450;
  fold.nodes[2].response[1] = 301;
  CHECK(!calibrationSegmentsDistinguishable(fold, 0, 1));
  return 0;
}

extern "C" int test_reversal_follows_quickly_and_preserves_noise_filter() {
  auto c = fixture();
  auto s = enabled();
  s.quiet_tau_us = 20000;
  s.moving_tau_us = 500;
  s.fast_speed_mm_s = 5000;
  HallPosition p;
  CHECK(p.load(c));
  CHECK(p.apply(s, 1, 1));
  CHECK(near(p.process(at(0, c, 0, 1000)).mm, 0));
  const auto forward = p.process(at(5, c, 1, 2000));
  CHECK(forward.valid && forward.mm > 3);
  const auto reverse = p.process(at(2, c, 2, 3000));
  CHECK(reverse.valid && magnitude(reverse.mm - reverse.raw_mm) < 0.50f);
  const auto follow = p.process(at(1.8f, c, 3, 4000));
  CHECK(follow.valid && magnitude(follow.mm - follow.raw_mm) < 0.23f);

  c.noise_mm = 0.4f;
  CHECK(p.load(c));
  p.process(at(0, c, 0, 1000));
  const auto fast = p.process(at(5, c, 1, 2000));
  const auto within_noise = p.process(at(4, c, 2, 3000));
  CHECK(within_noise.valid && magnitude(within_noise.mm - fast.mm) < 0.1f);
  CHECK(p.load(c));
  for (uint32_t i = 0; i < 40; ++i) {
    const auto e = p.process(at(i == 0 ? 0 : (i % 2 ? 0.1f : -0.1f), c, i,
                                0xfffffff0u + i * 1000));
    CHECK(e.valid && !e.active && magnitude(e.mm) < 0.04f);
  }
  return 0;
}

extern "C" int test_calibration_ignores_stale_job_and_stage_samples() {
  const auto c = fixture();
  HallCalibration job;
  CalibrationFeed feed;
  CHECK(startJob(job, 0xfffffff0u, c));
  Sample stale{};
  stale.ok = false;
  stale.timestamp_us = 0xffffff00u;
  job.tick(stale.timestamp_us);
  job.sample(stale);
  CHECK(job.status().stage == CalibrationStage::Baseline);
  CHECK(job.status().collected == 0 && job.status().error == CalibrationError::None);
  Sample empty{};
  for (auto &raw : empty.raw)
    raw = 2048;
  feed.capture(job, empty, 256);
  CHECK(job.status().stage == CalibrationStage::WaitReference);
  for (uint8_t i = 0; i < kChannels; ++i) {
    CHECK(job.captureReference(i, feed.time + 500));
    stale.timestamp_us = feed.time + 100;
    job.sample(stale);
    CHECK(job.status().stage == CalibrationStage::Reference);
    CHECK(job.status().collected == 0);
    feed.capture(job, at(kSensorMm[i], c, 0, 0), 128);
  }
  CHECK(job.captureNode(c.left_mm, feed.time + 500));
  stale.timestamp_us = feed.time + 100;
  job.sample(stale);
  CHECK(job.status().stage == CalibrationStage::NodeCapture);
  CHECK(job.status().collected == 0);
  feed.capture(job, at(c.left_mm, c, 0, 0), 128);
  CHECK(job.status().stage == CalibrationStage::WaitNode && job.status().nodes == 1);
  job.tick(0xfffffff0u + 180000000u);
  CHECK(job.status().error == CalibrationError::Timeout);
  return 0;
}

extern "C" int test_calibration_static_windows_reject_uniform_drift() {
  const auto c = fixture();
  Sample empty{};
  for (auto &raw : empty.raw)
    raw = 2048;
  for (uint8_t stage = 0; stage < 3; ++stage) {
    HallCalibration job;
    CalibrationFeed feed;
    CHECK(startJob(job, feed.time, c));
    Sample initial = empty;
    if (stage > 0) {
      for (uint16_t i = 0; i < 256; ++i) {
        Sample jitter = empty;
        jitter.raw[0] += i % 2 ? 3 : -3;
        feed.capture(job, jitter, 1);
      }
      CHECK(job.status().stage == CalibrationStage::WaitReference);
      for (uint8_t i = 0; i < (stage == 1 ? 0 : kChannels); ++i) {
        CHECK(job.captureReference(i, feed.time));
        feed.capture(job, at(kSensorMm[i], c, 0, 0), 128);
      }
      if (stage == 1) {
        CHECK(job.captureReference(0, feed.time));
        initial = at(kSensorMm[0], c, 0, 0);
      } else {
        CHECK(job.captureNode(c.left_mm, feed.time));
        initial = at(c.left_mm, c, 0, 0);
      }
    }
    const uint16_t count = stage == 0 ? 256 : 128;
    for (uint16_t i = 0; i < count; ++i) {
      Sample drift = initial;
      drift.raw[stage] += 10 * i / count;
      feed.capture(job, drift, 1);
    }
    CHECK(job.status().stage == CalibrationStage::Failed);
    CHECK(job.status().error == CalibrationError::Noisy);
    CHECK(job.status().fail_reason == CalibrationFailReason::StaticDrift);
  }
  return 0;
}

extern "C" int test_sweep_transient_frames_gap_and_incomplete_finish() {
  const auto c = fixture();
  HallCalibration job;
  CalibrationFeed feed;
  CHECK(prepare(job, feed, c));
  feed.capture(job, at(c.left_mm, c, 0, 0), 1);
  CHECK(job.status().sweep_left);
  CHECK(!job.finishSweep(feed.time));
  CHECK(job.status().stage == CalibrationStage::Sweep && job.running());
  CHECK(job.status().error == CalibrationError::MissingCoverage);
  CHECK(!job.candidate().valid);
  Sample adc_fault = at(0, c, 0, 0);
  adc_fault.ok = false;
  auto saturated = at(0, c, 0, 0);
  saturated.raw[0] = 4095;
  auto off_curve = at(0, c, 0, 0);
  off_curve.raw[0] = 4000;
  feed.capture(job, adc_fault, 1);
  feed.capture(job, saturated, 1);
  feed.time += 20000;
  feed.capture(job, off_curve, 1);
  CHECK(job.status().stage == CalibrationStage::Sweep);
  CHECK(job.status().sweep_segments == 0 && job.status().sweep_left);
  for (int i = 1; i <= 320; ++i) {
    if (i == 80 || i == 160 || i == 240)
      feed.capture(job, off_curve, 1);
    feed.capture(job, at(c.left_mm + i * 0.25f, c, 0, 0), 1);
  }
  CHECK(job.finishSweep(feed.time));
  CHECK(job.status().stage == CalibrationStage::Completed);
  CHECK(job.status().error == CalibrationError::None);
  CHECK(validateCalibration(job.candidate()));

  CHECK(prepare(job, feed, c));
  feed.capture(job, off_curve, 2);
  CHECK(job.status().stage == CalibrationStage::Sweep);
  ++feed.seq; // A skipped attempt breaks a streak even at a short interval.
  feed.capture(job, off_curve, 2);
  CHECK(job.status().stage == CalibrationStage::Sweep);
  feed.capture(job, off_curve, 1);
  CHECK(job.status().stage == CalibrationStage::Failed);
  CHECK(job.status().error == CalibrationError::InvalidMap);
  CHECK(job.status().fail_reason == CalibrationFailReason::SweepOffCurve);
  return 0;
}

#ifdef HALL_SIMULATE_RP2040_ADC
namespace {
constexpr uint32_t kStallConversion = 1u << 0;
constexpr uint32_t kStallReset = 1u << 1;
constexpr uint32_t kStallReady = 1u << 2;
constexpr uint32_t kConversionError = 1u << 3;
constexpr uint32_t kStopTimer = 1u << 4;
constexpr uint32_t kHideReady = 1u << 5;
struct AdcControl {
  uint32_t faults, resets, conversions, clock;
};
volatile AdcControl &adcControl() {
  return *reinterpret_cast<volatile AdcControl *>(0x50000000u);
}
uint32_t gpio_functions = 0, gpio_inputs = 0, gpio_pulls = 0, gpio_mask = 0;
bool wrong_pin_config = false;
} // namespace

extern "C" void gpio_set_function(unsigned pin, unsigned function) {
  ++gpio_functions;
  gpio_mask |= 1u << pin;
  wrong_pin_config |= function != 31;
}
extern "C" void gpio_set_input_enabled(unsigned, bool enabled) {
  ++gpio_inputs;
  wrong_pin_config |= enabled;
}
extern "C" void gpio_set_pulls(unsigned, bool up, bool down) {
  ++gpio_pulls;
  wrong_pin_config |= up || down;
}

extern "C" int test_rp2040_adc_timeout_streak_and_clean_first_sample() {
  auto &sim = adcControl();
  HallAdcRp2040 adc;
  uint16_t raw = 0;
  CHECK(!adc.read12(0, raw));
  CHECK(adc.begin());
  CHECK(sim.resets == 1 && gpio_functions == 3);
  sim.faults = kConversionError;
  for (uint8_t i = 0; i < 4; ++i)
    CHECK(!adc.read12(1, raw));
  CHECK(sim.resets == 1);
  for (uint8_t pass = 0; pass < 2; ++pass) {
    sim.faults = kHideReady;
    CHECK(!adc.read12(1, raw));
    CHECK(!adc.read12(1, raw));
    CHECK(sim.resets == 1);
    sim.faults = 0;
    CHECK(adc.read12(1, raw));
    CHECK(raw == 1100 + sim.conversions);
  }
  sim.faults = kStallConversion;
  sim.clock = 0xfffffff5u;
  raw = 77;
  CHECK(!adc.read12(0, raw));
  CHECK(sim.clock < 20); // Conversion deadline crosses the 32-bit timer wrap.
  CHECK(!adc.read12(0, raw));
  CHECK(sim.resets == 1 && raw == 77);
  CHECK(!adc.read12(0, raw));
  CHECK(sim.resets == 2 && gpio_functions == 3 && raw == 77);
  sim.faults = 0;
  sim.clock += 1000;
  const auto previous_conversions = sim.conversions;
  CHECK(adc.read12(2, raw));
  CHECK(sim.resets == 2 && sim.conversions == previous_conversions + 2);
  CHECK(raw == 1200 + previous_conversions + 2);
  CHECK(gpio_functions == 6 && gpio_inputs == 6 && gpio_pulls == 6);
  CHECK(gpio_mask == (7u << 26) && !wrong_pin_config);
  const auto adc_cs = *reinterpret_cast<volatile uint32_t *>(0x4004c000u);
  CHECK((adc_cs & ((31u << 16) | (1u << 1))) == 0);
  return 0;
}

extern "C" int test_rp2040_adc_reset_waits_are_bounded_and_retry() {
  auto &sim = adcControl();
  HallAdcRp2040 adc;
  uint16_t raw = 99;
  sim.faults = kStallReset | kStopTimer;
  CHECK(!adc.begin());
  CHECK(sim.resets == 1 && gpio_functions == 0);
  sim.faults = 0;
  CHECK(adc.begin());
  sim.faults = kStallConversion | kStopTimer;
  for (uint8_t i = 0; i < 3; ++i)
    CHECK(!adc.read12(0, raw));
  CHECK(sim.resets == 3 && raw == 99);

  sim.faults = kStallReset;
  sim.clock += 1000;
  const auto before_reset_poll = sim.clock;
  CHECK(!adc.read12(0, raw));
  CHECK(sim.clock - before_reset_poll < 5);
  CHECK(gpio_functions == 3);
  sim.faults = kStallReady;
  for (uint8_t i = 0; i < 3; ++i)
    CHECK(!adc.read12(0, raw));
  CHECK(sim.resets == 4);
  CHECK(!adc.read12(0, raw));
  sim.clock += 1000;
  const auto before_ready_poll = sim.clock;
  CHECK(!adc.read12(0, raw));
  CHECK(sim.clock - before_ready_poll < 5);
  CHECK(gpio_functions == 3);

  sim.faults = 0;
  for (uint8_t i = 0; i < 3; ++i)
    CHECK(!adc.read12(0, raw));
  CHECK(sim.resets == 5 && raw == 99);
  CHECK(adc.read12(0, raw));
  CHECK(raw == 1000 + sim.conversions && gpio_functions == 6);
  return 0;
}
#endif
