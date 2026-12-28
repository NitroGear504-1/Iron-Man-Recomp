// SPDX-License-Identifier: GPL-3.0-only
// The camera behind the player leans with his acceleration. The title takes how far he
// came in this frame, less how far in the last one, over the square of the length of a
// frame. That is right when all frames are as long as each other. Otherwise the smallest
// difference between two frames moves the camera, 4 times as far at 120 FPS as at 60 and
// 16 times at 240. This measures the acceleration over a frame of the console at any rate,
// which at an even 60 FPS is what the title does.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace ironman {

using Vec = std::array<float, 3>;

class CameraMotion {
 public:
  // `place` is where the player is now, and `step` the length of this frame. Returns the
  // acceleration.
  Vec Accelerate(const Vec& place, float step) {
    steps_ = {step, steps_[0], steps_[1]};
    if (count_ == 0) {
      Add(place, 0);
      return {};
    }
    // The player moves before or after the camera does, so the way he came can belong to
    // this frame or to one of the two before. Frames of another length than the last one
    // tell which: with the right one his speed stays the same.
    const Vec& before = At(0).place;
    Vec way;
    for (size_t k = 0; k < 3; ++k) way[k] = place[k] - before[k];
    const auto [low, high] = std::minmax({steps_[0], steps_[1], steps_[2]});
    std::array<Vec, 3> speeds{};
    for (size_t i = 0; i < 3; ++i) {
      if (steps_[i] <= 0) continue;
      float change = 0;
      for (size_t k = 0; k < 3; ++k) {
        speeds[i][k] = way[k] / steps_[i];
        change += (speeds[i][k] - speeds_[i][k]) * (speeds[i][k] - speeds_[i][k]);
      }
      if (low > 0 && high > low * kUneven)
        errors_[i] = 0.95f * errors_[i] + std::min(std::sqrt(change), 100.0f);
    }
    speeds_ = speeds;
    const size_t best = size_t(std::ranges::min_element(errors_) - errors_.begin());
    const float length = steps_[best] > 0 ? steps_[best] : step;
    if (length <= 0) return last_;
    Add(place, At(0).time + length);

    const double window = std::max(kConsoleFrame, double(high));
    const double now = At(0).time;
    if (now - At(count_ - 1).time < 2 * window * 0.999) return last_ = {};
    const Vec one = Place(now - window), two = Place(now - 2 * window);
    for (size_t k = 0; k < 3; ++k)
      last_[k] = std::clamp(
          float(((double(place[k]) - one[k]) - (double(one[k]) - two[k])) / (window * window)),
          -kMost, kMost);
    return last_;
  }

 private:
  // When frames are uneven enough to tell. At 100 m/s a part in 1000 already moves the camera.
  static constexpr float kUneven = 1.0005f;
  static constexpr double kConsoleFrame = 1.0 / 60;
  // The title's own limit at 60 FPS, half a meter for each frame.
  static constexpr float kMost = 0.5f * 60 * 60;

  struct Sample {
    Vec place{};
    double time = 0;
  };
  // Of two frames of 1/60 s, at 240 FPS and more.
  static constexpr size_t kSamples = 32;

  const Sample& At(size_t back) const { return samples_[(next_ + kSamples - 1 - back) % kSamples]; }
  void Add(const Vec& place, double time) {
    samples_[next_] = {place, time};
    next_ = (next_ + 1) % kSamples;
    count_ = std::min(count_ + 1, kSamples);
  }
  Vec Place(double time) const {
    size_t i = 1;
    while (i + 1 < count_ && At(i).time > time) ++i;
    const Sample &old = At(i), &young = At(i - 1);
    const double part =
        young.time > old.time ? std::clamp((time - old.time) / (young.time - old.time), 0.0, 1.0) : 1;
    Vec out;
    for (size_t k = 0; k < 3; ++k)
      out[k] = float(old.place[k] + (double(young.place[k]) - old.place[k]) * part);
    return out;
  }

  std::array<Sample, kSamples> samples_{};
  size_t next_ = 0, count_ = 0;
  std::array<float, 3> steps_{}, errors_{};
  std::array<Vec, 3> speeds_{};
  Vec last_{};
};

// Something that goes half the way to its place in each frame at 60 FPS: how much farther
// than half it has to go in a frame of `step` seconds, as a factor.
inline float HalfWayFactor(float step) { return 2 * (1 - std::exp2(-step * 60)); }

}  // namespace ironman
