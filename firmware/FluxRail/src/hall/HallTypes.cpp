#include "HallTypes.h"
#include <math.h>

namespace fluxrail {
namespace hall {
float clamp(float x, float lo, float hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}
float magnitude(float x) { return x < 0 ? -x : x; }
float squareRoot(float x) {
  if (x <= 0)
    return 0;
  float y = x > 1 ? x : 1;
  for (uint8_t i = 0; i < 24; ++i)
    y = 0.5f * (y + x / y);
  return y;
}
static bool between(float v, float lo, float hi) {
  return isfinite(v) && v >= lo && v <= hi;
}
namespace {
constexpr float kAmbiguityGapMm = 2.0f;
constexpr float kAmbiguityFloor2 = 25.0f;

float noiseEnergy(const Node &node) {
  float energy = 0;
  for (float sigma : node.noise)
    energy += sigma * sigma;
  return energy;
}

float segmentNoiseEnergy(const Calibration &c, uint8_t segment) {
  const float a = noiseEnergy(c.nodes[segment]);
  const float b = noiseEnergy(c.nodes[segment + 1]);
  return a > b ? a : b;
}

float ambiguityThreshold2(float a_noise2, float b_noise2) {
  const float three_sigma2 = 9.0f * (a_noise2 + b_noise2);
  return three_sigma2 > kAmbiguityFloor2 ? three_sigma2 : kAmbiguityFloor2;
}

struct ResponseVector {
  float x, y, z;
  ResponseVector operator-(const ResponseVector &b) const {
    return {x - b.x, y - b.y, z - b.z};
  }
  ResponseVector operator*(float s) const { return {x * s, y * s, z * s}; }
  float dot(const ResponseVector &b) const { return x * b.x + y * b.y + z * b.z; }
  ResponseVector cross(const ResponseVector &b) const {
    return {y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x};
  }
};

ResponseVector asVector(const Node &node) {
  return {node.response[0], node.response[1], node.response[2]};
}

float pointSegmentDistance2(ResponseVector offset, ResponseVector delta) {
  const float length2 = delta.dot(delta);
  const float t = length2 > 0 ? clamp(offset.dot(delta) / length2, 0, 1) : 0;
  const ResponseVector error = offset - delta * t;
  return error.dot(error);
}

float segmentDistance2(ResponseVector a0, ResponseVector a1,
                       ResponseVector b0, ResponseVector b1) {
  const ResponseVector a = a1 - a0, b = b1 - b0, offset = b0 - a0;
  const ResponseVector normal = a.cross(b);
  const float normal2 = normal.dot(normal);
  // 内部最小值在两条无限直线的公垂线上，否则至少有一个点位于端点。
  if (normal2 > 0) {
    const float t = offset.cross(b).dot(normal);
    const float u = offset.cross(a).dot(normal);
    if (t >= 0 && t <= normal2 && u >= 0 && u <= normal2) {
      const float height = offset.dot(normal);
      return (height / normal2) * height;
    }
  }
  const float edges[] = {pointSegmentDistance2(a0 - b0, b),
                         pointSegmentDistance2(a1 - b0, b),
                         pointSegmentDistance2(b0 - a0, a),
                         pointSegmentDistance2(b1 - a0, a)};
  float nearest = edges[0];
  for (float d2 : edges)
    if (d2 < nearest)
      nearest = d2;
  return nearest;
}

float adjacentDistance2(const Node &a, const Node &joint, const Node &b) {
  const float left_mm = joint.mm - a.mm, right_mm = b.mm - joint.mm;
  if (left_mm + right_mm <= kAmbiguityGapMm)
    return 1e30f;
  const ResponseVector left = (asVector(a) - asVector(joint)) * (1 / left_mm);
  const ResponseVector right = (asVector(b) - asVector(joint)) * (1 / right_mm);
  // 共用端点的响应差为零。相隔超过 2mm 的点对向端点同比缩放，
  // 距离只会缩小，因此只需求物理间距恰为 2mm 的边界上的最小值。
  const float lo = clamp(kAmbiguityGapMm - right_mm, 0, left_mm);
  const float hi = clamp(kAmbiguityGapMm, 0, left_mm);
  const ResponseVector from = left * lo - right * (kAmbiguityGapMm - lo);
  const ResponseVector to = left * hi - right * (kAmbiguityGapMm - hi);
  return pointSegmentDistance2(from * -1, to - from);
}
} // namespace

bool calibrationSegmentsDistinguishable(const Calibration &c, uint8_t first,
                                       uint8_t second) {
  const Node &a = c.nodes[first], &b = c.nodes[first + 1];
  const Node &d = c.nodes[second], &e = c.nodes[second + 1];
  const float distance2 =
      second == first + 1 ? adjacentDistance2(a, b, e)
                          : segmentDistance2(asVector(a), asVector(b),
                                             asVector(d), asVector(e));
  return distance2 > ambiguityThreshold2(segmentNoiseEnergy(c, first),
                                         segmentNoiseEnergy(c, second));
}

bool validateSettings(const Settings &s) {
  return between(s.center_gain, 0.1f, 8) && between(s.range_min, 0, 1) &&
         between(s.range_max, 0, 1) && s.range_min < s.range_max &&
         s.quiet_tau_us <= 20000 && s.moving_tau_us <= s.quiet_tau_us &&
         between(s.fast_speed_mm_s, 1, 5000) &&
         between(s.activity_mm, 0.01f, 5) && s.activity_hold_us <= 100000 &&
         between(s.enter_signal, 1, 12000) &&
         between(s.exit_signal, 1, s.enter_signal) &&
         between(s.curve_tolerance, 1, 1000) && s.max_gap_us >= 1000 &&
         s.max_gap_us <= 100000;
}
void responses(const Sample &s, const Calibration &c, float out[kChannels]) {
  for (uint8_t i = 0; i < kChannels; ++i)
    out[i] = (float(s.raw[i]) - c.baseline[i]) * c.polarity[i] * c.gain[i];
}
Projection project(const float r[kChannels], const Calibration &c) {
  Projection best{};
  best.distance2 = 1e30f;
  if (c.node_count < 2 || c.node_count > kMaxNodes) {
    best.ambiguous = true;
    return best;
  }
  float distances[kMaxNodes - 1];
  float positions[kMaxNodes - 1];
  // 最多16段，每段常量工作量。不对绝对坐标求差值或积分。
  for (uint8_t j = 0; j + 1 < c.node_count; ++j) {
    const Node &a = c.nodes[j], &b = c.nodes[j + 1];
    float norm = 0, dot = 0;
    for (uint8_t i = 0; i < kChannels; ++i) {
      const float d = b.response[i] - a.response[i];
      norm += d * d;
      dot += (r[i] - a.response[i]) * d;
    }
    const float t = norm > 0 ? clamp(dot / norm, 0, 1) : 0;
    float d2 = 0;
    for (uint8_t i = 0; i < kChannels; ++i) {
      const float error =
          r[i] - (a.response[i] + t * (b.response[i] - a.response[i]));
      d2 += error * error;
    }
    distances[j] = d2;
    positions[j] = a.mm + t * (b.mm - a.mm);
    if (d2 < best.distance2)
      best = {positions[j], d2, t, j, false};
  }
  // 两个相距明显的投影残差若只差一个噪声量级，无法可靠选择分支。
  const float best_noise2 = segmentNoiseEnergy(c, best.segment);
  for (uint8_t j = 0; j + 1 < c.node_count; ++j) {
    if (magnitude(positions[j] - best.mm) > kAmbiguityGapMm &&
        distances[j] <= best.distance2 +
                            ambiguityThreshold2(best_noise2, segmentNoiseEnergy(c, j))) {
      best.ambiguous = true;
      break;
    }
  }
  return best;
}
bool validateCalibrationStructure(const Calibration &c) {
  if (!c.valid || c.version != kCalibrationVersion ||
      c.node_count < kMinNodes || c.node_count > kMaxNodes ||
      !between(c.left_mm, -200, 200) || !between(c.right_mm, -200, 200) ||
      c.right_mm - c.left_mm < 1 || !between(c.noise_mm, 0, 5) ||
      !c.sweep_left || !c.sweep_right ||
      c.sweep_segments != ((1u << (c.node_count - 1)) - 1u))
    return false;
  for (uint8_t i = 0; i < kChannels; ++i)
    if (!between(c.baseline[i], 16, 4079) ||
        !between(c.baseline_noise[i], 0, 8) || !between(c.gain[i], 0.1f, 10) ||
        (c.polarity[i] != 1 && c.polarity[i] != -1))
      return false;
  if (magnitude(c.nodes[0].mm - c.left_mm) > 0.01f ||
      magnitude(c.nodes[c.node_count - 1].mm - c.right_mm) > 0.01f)
    return false;
  // 至少覆盖传感器上方、两交接区和真实端点，节点最大间距20mm。
  const float landmarks[5] = {kSensorMm[0], kSensorMm[0] * 0.5f, 0,
                              kSensorMm[2] * 0.5f, kSensorMm[2]};
  for (float mm : landmarks) {
    if (mm < c.left_mm || mm > c.right_mm)
      continue; // 实测行程可短于传感器跨度。
    bool found = false;
    for (uint8_t j = 0; j < c.node_count; ++j)
      if (magnitude(c.nodes[j].mm - mm) <= 2)
        found = true;
    if (!found)
      return false;
  }
  for (uint8_t j = 0; j < c.node_count; ++j) {
    const Node &n = c.nodes[j];
    float sum = 0;
    if (!between(n.mm, c.left_mm, c.right_mm))
      return false;
    for (uint8_t i = 0; i < kChannels; ++i) {
      if (!between(n.response[i], -4095, 4095) || !between(n.noise[i], 0, 80))
        return false;
      // 保存数据也检查对应原始ADC不饱和，不信任外部valid字段。
      const float raw =
          c.baseline[i] + n.response[i] / (c.polarity[i] * c.gain[i]);
      if (!between(raw, 9, 4086))
        return false;
      if (n.response[i] > 0)
        sum += n.response[i];
    }
    if (sum < 80)
      return false;
    if (j) {
      const Node &prev = c.nodes[j - 1];
      const float gap = n.mm - prev.mm;
      float norm = 0, noise2 = 0;
      for (uint8_t i = 0; i < kChannels; ++i) {
        const float d = n.response[i] - prev.response[i];
        norm += d * d;
        noise2 += n.noise[i] * n.noise[i] + prev.noise[i] * prev.noise[i];
      }
      if (gap < 0.5f || gap > 20 || norm < 100 || norm <= 36 * noise2)
        return false;
    }
  }
  return true;
}
bool validateCalibration(const Calibration &c) {
  if (!validateCalibrationStructure(c))
    return false;
  // 验证整条折线的段对；实际磁场在标签间仍需由扫轨验证。
  for (uint8_t j = 0; j + 1 < c.node_count; ++j)
    for (uint8_t k = j + 1; k + 1 < c.node_count; ++k)
      if (!calibrationSegmentsDistinguishable(c, j, k))
        return false;
  return true;
}
} // namespace hall
} // namespace fluxrail
