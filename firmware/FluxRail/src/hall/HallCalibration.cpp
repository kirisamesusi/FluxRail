#include "HallCalibration.h"
#include <math.h>

namespace fluxrail {
namespace hall {
namespace {
constexpr int32_t kJobTimeoutUs = 180000000;
constexpr uint32_t kMaxSampleGapUs = 10000;
constexpr uint8_t kSweepBadFrameLimit = 3;
constexpr uint8_t kMapBatchesPerSegment = 5;

bool before(uint32_t timestamp, uint32_t reference) {
  return static_cast<int32_t>(timestamp - reference) < 0;
}
} // namespace

bool HallCalibration::running() const {
  return status_.stage >= CalibrationStage::Baseline &&
         status_.stage <= CalibrationStage::Sweep;
}
void HallCalibration::fail(CalibrationError error, CalibrationFailReason reason) {
  candidate_.valid = false;
  status_.error = error;
  status_.fail_reason = reason;
  status_.stage = CalibrationStage::Failed;
}
void HallCalibration::rejectFrame(CalibrationError error,
                                  CalibrationFailReason reason) {
  if (status_.stage != CalibrationStage::Sweep ||
      ++sweep_bad_frames_ >= kSweepBadFrameLimit)
    fail(error, reason);
}
void HallCalibration::beginCapture(CalibrationStage stage, uint16_t count,
                                   uint32_t now) {
  status_.stage = stage;
  stage_started_us_ = now;
  status_.collected = 0;
  status_.required = count;
  for (uint8_t i = 0; i < kChannels; ++i) {
    mean_[i] = 0;
    m2_[i] = 0;
    half_delta_[i] = 0;
  }
  have_sample_ = false;
}
bool HallCalibration::start(uint32_t id, uint32_t now, bool removed, float left,
                            float right) {
  if (running() || !id)
    return false;
  if (!removed) {
    status_ = {};
    status_.job_id = id;
    fail(CalibrationError::MagnetNotRemoved);
    return false;
  }
  if (!isfinite(left) || !isfinite(right) || left < -200 || left > 200 ||
      right < -200 || right > 200 || right - left < 1)
    return false;
  candidate_ = {};
  candidate_.left_mm = left;
  candidate_.right_mm = right;
  status_ = {};
  status_.job_id = id;
  started_us_ = now;
  beginCapture(CalibrationStage::Baseline, 256, now);
  return true;
}
bool HallCalibration::captureReference(uint8_t channel, uint32_t now) {
  tick(now);
  if (status_.stage != CalibrationStage::WaitReference ||
      channel != status_.next_reference)
    return false;
  beginCapture(CalibrationStage::Reference, 128, now);
  return true;
}
bool HallCalibration::captureNode(float mm, uint32_t now) {
  tick(now);
  if (status_.stage != CalibrationStage::WaitNode ||
      candidate_.node_count >= kMaxNodes || !isfinite(mm) ||
      mm < candidate_.left_mm || mm > candidate_.right_mm)
    return false;
  // 按左到右录入，错误标签不修改候选；不猜坐标、不自动拿80mm作行程。
  if ((!candidate_.node_count && magnitude(mm - candidate_.left_mm) > 0.01f) ||
      (candidate_.node_count &&
       mm - candidate_.nodes[candidate_.node_count - 1].mm < 0.5f))
    return false;
  node_mm_ = mm;
  beginCapture(CalibrationStage::NodeCapture, 128, now);
  return true;
}
bool HallCalibration::beginSweep(uint32_t now) {
  tick(now);
  if (status_.stage != CalibrationStage::WaitNode)
    return false;
  // 先验证地图自身；完整扫证据此时临时补齐，仅用于同一验证函数。
  candidate_.valid = true;
  candidate_.sweep_left = true;
  candidate_.sweep_right = true;
  candidate_.sweep_segments =
      (1u << (candidate_.node_count ? candidate_.node_count - 1 : 0)) - 1u;
  candidate_.noise_mm = 0;
  for (uint8_t j = 0; j + 1 < candidate_.node_count; ++j) {
    const Node &a = candidate_.nodes[j], &b = candidate_.nodes[j + 1];
    float d2 = 0, n2 = 0;
    for (uint8_t i = 0; i < kChannels; ++i) {
      const float d = b.response[i] - a.response[i];
      d2 += d * d;
      n2 += a.noise[i] * a.noise[i] + b.noise[i] * b.noise[i];
    }
    const float noise = d2 > 0 ? (b.mm - a.mm) * squareRoot(n2 / d2) : 100;
    if (noise > candidate_.noise_mm)
      candidate_.noise_mm = noise;
  }
  const bool good = validateCalibrationStructure(candidate_);
  candidate_.valid = false;
  candidate_.sweep_segments = 0;
  candidate_.sweep_left = false;
  candidate_.sweep_right = false;
  if (!good) {
    fail(CalibrationError::InvalidMap);
    return false;
  }
  // 每周期最多检查三个段对，沿用现有 MapCheck 的进度和采样节奏。
  status_.stage = CalibrationStage::MapCheck;
  stage_started_us_ = now;
  status_.required = (candidate_.node_count - 1) * kMapBatchesPerSegment;
  status_.collected = 0;
  have_sample_ = false;
  return true;
}
bool HallCalibration::finishSweep(uint32_t now) {
  tick(now);
  if (status_.stage != CalibrationStage::Sweep)
    return false;
  const uint32_t all_segments = (1u << (candidate_.node_count - 1)) - 1u;
  if (!candidate_.sweep_left || !candidate_.sweep_right ||
      candidate_.sweep_segments != all_segments) {
    status_.error = CalibrationError::MissingCoverage;
    return false;
  }
  candidate_.valid = true;
  status_.error = CalibrationError::None;
  status_.stage = CalibrationStage::Completed;
  return true;
}
void HallCalibration::tick(uint32_t now) {
  // 整个任务最长180秒；调用者可以显式取消后再开新任务。
  if (running() && static_cast<int32_t>(now - started_us_) >= kJobTimeoutUs)
    fail(CalibrationError::Timeout);
}
void HallCalibration::cancel() {
  if (!running())
    return;
  candidate_.valid = false;
  status_.stage = CalibrationStage::Cancelled;
  status_.error = CalibrationError::Cancelled;
}
void HallCalibration::sample(const Sample &s) {
  tick(s.timestamp_us);
  if (!running() || before(s.timestamp_us, stage_started_us_))
    return;
  if (status_.stage == CalibrationStage::WaitReference ||
      status_.stage == CalibrationStage::WaitNode)
    return;
  // 忽略重复和乱序样本。扫轨缺采只打断连续性，已经验证的覆盖仍然有效。
  if (have_sample_) {
    if (s.sequence == last_sequence_ || s.timestamp_us == last_sample_us_ ||
        before(s.timestamp_us, last_sample_us_))
      return;
    const bool gap = s.timestamp_us - last_sample_us_ > kMaxSampleGapUs;
    const bool missing = s.sequence - last_sequence_ != 1u;
    if (gap || missing) {
      if (status_.stage != CalibrationStage::Sweep) {
        fail(CalibrationError::SamplingError, gap ? CalibrationFailReason::SampleGap
                                                  : CalibrationFailReason::SequenceGap);
        return;
      }
      sweep_bad_frames_ = 0;
    }
  }
  have_sample_ = true;
  last_sequence_ = s.sequence;
  last_sample_us_ = s.timestamp_us;
  if (!s.ok) {
    rejectFrame(CalibrationError::SamplingError, CalibrationFailReason::AdcFrame);
    return;
  }
  for (uint16_t r : s.raw)
    if (r <= 8 || r >= 4087) {
      rejectFrame(CalibrationError::Saturated);
      return;
    }
  if (status_.stage == CalibrationStage::MapCheck) {
    const uint8_t segment = status_.collected / kMapBatchesPerSegment;
    const uint8_t batch = status_.collected % kMapBatchesPerSegment;
    for (uint8_t other = segment + 1 + batch; other + 1 < candidate_.node_count;
         other += kMapBatchesPerSegment)
      if (!calibrationSegmentsDistinguishable(candidate_, segment, other)) {
        fail(CalibrationError::InvalidMap, CalibrationFailReason::AmbiguousCurve);
        return;
      }
    ++status_.collected;
    if (status_.collected == status_.required) {
      status_.stage = CalibrationStage::Sweep;
      status_.collected = 0;
      status_.required = 0;
      have_sample_ = false; // 随后的真实扫重新建立采样参考。
      stage_started_us_ = s.timestamp_us + 1u;
      sweep_bad_frames_ = 0;
    }
    return;
  }
  if (status_.stage == CalibrationStage::Sweep) {
    float r[kChannels]{};
    responses(s, candidate_, r);
    const Projection p = project(r, candidate_);
    // 只用有效样本累计覆盖，连续坏帧才结束任务。
    float signal = 0;
    for (float value : r)
      if (value > 0)
        signal += value;
    if (p.ambiguous || p.distance2 > 35 * 35 || signal < 80) {
      const auto reason = signal < 80 ? CalibrationFailReason::SweepWeakField
                           : p.ambiguous ? CalibrationFailReason::SweepAmbiguous
                                         : CalibrationFailReason::SweepOffCurve;
      rejectFrame(CalibrationError::InvalidMap, reason);
      return;
    }
    sweep_bad_frames_ = 0;
    if (p.fraction >= 0.2f && p.fraction <= 0.8f)
      candidate_.sweep_segments |= 1u << p.segment;
    if (p.segment == 0 && p.fraction <= 0.05f)
      candidate_.sweep_left = true;
    if (p.segment + 2 == candidate_.node_count && p.fraction >= 0.95f)
      candidate_.sweep_right = true;
    status_.sweep_segments = candidate_.sweep_segments;
    status_.sweep_left = candidate_.sweep_left;
    status_.sweep_right = candidate_.sweep_right;
    return;
  }
  ++status_.collected;
  // Welford在线均值/方差，无保存样本数组、长窗口或等待循环。
  for (uint8_t i = 0; i < kChannels; ++i) {
    half_delta_[i] += status_.collected <= status_.required / 2
                          ? -static_cast<int32_t>(s.raw[i])
                          : s.raw[i];
    const float d = s.raw[i] - mean_[i];
    mean_[i] += d / status_.collected;
    m2_[i] += d * (s.raw[i] - mean_[i]);
  }
  if (status_.collected == status_.required)
    finishCapture();
}
void HallCalibration::finishCapture() {
  float noise[kChannels]{};
  const float half_count = status_.required / 2;
  const float mean_gap_scale = 6 / squareRoot(status_.required);
  for (uint8_t i = 0; i < kChannels; ++i) {
    noise[i] = squareRoot(m2_[i] / (status_.collected - 1));
    if (noise[i] > 8) {
      fail(CalibrationError::Noisy);
      return;
    }
  }
  for (uint8_t i = 0; i < kChannels; ++i) {
    const float mean_gap = magnitude(half_delta_[i] / half_count);
    if (mean_gap > 2.0f && mean_gap > mean_gap_scale * noise[i]) {
      fail(CalibrationError::Noisy, CalibrationFailReason::StaticDrift);
      return;
    }
  }
  if (status_.stage == CalibrationStage::Baseline) {
    for (uint8_t i = 0; i < kChannels; ++i) {
      candidate_.baseline[i] = mean_[i];
      candidate_.baseline_noise[i] = noise[i];
    }
    status_.stage = CalibrationStage::WaitReference;
    return;
  }
  if (status_.stage == CalibrationStage::Reference) {
    const uint8_t channel = status_.next_reference;
    const float d = mean_[channel] - candidate_.baseline[channel];
    if (magnitude(d) < 80) {
      fail(CalibrationError::WeakReference);
      return;
    }
    reference_[channel] = magnitude(d);
    candidate_.polarity[channel] = d > 0 ? 1 : -1;
    ++status_.next_reference;
    if (status_.next_reference < kChannels) {
      status_.stage = CalibrationStage::WaitReference;
      return;
    }
    const float average = (reference_[0] + reference_[1] + reference_[2]) / 3;
    for (uint8_t i = 0; i < kChannels; ++i)
      candidate_.gain[i] = average / reference_[i];
    status_.stage = CalibrationStage::WaitNode;
    return;
  }
  Node &n = candidate_.nodes[candidate_.node_count];
  n.mm = node_mm_;
  for (uint8_t i = 0; i < kChannels; ++i) {
    n.response[i] = (mean_[i] - candidate_.baseline[i]) *
                    candidate_.polarity[i] * candidate_.gain[i];
    // 空场及标签噪声合并，提醒集成层noise_mm只是由响应斜率估计。
    n.noise[i] =
        squareRoot(noise[i] * noise[i] + candidate_.baseline_noise[i] *
                                             candidate_.baseline_noise[i]) *
        candidate_.gain[i];
  }
  ++candidate_.node_count;
  status_.nodes = candidate_.node_count;
  status_.stage = CalibrationStage::WaitNode;
}
} // namespace hall
} // namespace fluxrail
