// SPDX-License-Identifier: GPL-3.0-only
// Upscaling Quality > Auto: how much smaller the scene is than the picture, so that the graphics
// card is done in time for the frame rate that the player chose. The scene only gets smaller
// while frames come too late for that and the processor has to wait for the graphics card. How
// long the graphics card takes does not tell it: with little to do it lowers its clock, until a
// small scene takes as long as there is time. When the processor is what takes long, it never
// waits, and a smaller scene would not be any faster.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace ironman::d3d12 {

class AutoScale {
public:
  // How many times less wide and high the scene is.
  // A change costs nothing, so they are close to each other.
  static constexpr std::array<float, 31> kSteps = {
      1.0f,  1.04f, 1.08f, 1.12f, 1.16f, 1.2f,  1.25f, 1.3f,  1.35f, 1.4f, 1.45f,
      1.5f,  1.56f, 1.62f, 1.68f, 1.75f, 1.82f, 1.9f,  2.0f,  2.06f, 2.13f, 2.2f,
      2.28f, 2.36f, 2.45f, 2.54f, 2.63f, 2.72f, 2.81f, 2.9f,  3.0f};
  // Of a frame that the graphics card has finished, in milliseconds.
  struct Frame {
    double gpu = 0;       // How long that took,
    double interval = 0;  // how long it is since the frame before,
    double wait = 0;      // and how long the processor waited for it.
  };
  float Scale() const { return kSteps[step_]; }
  // After a pause or with another frame rate, what was measured says nothing.
  void Forget() { known_ = false, settle_ = 1, late_ = idle_ = probe_ = 0; }
  // For a new scene.
  void Start() {
    Forget();
    step_ = kStart;
    patience_ = kPatience;
    larger_ = false;
  }

  // `scale` is the one that the frame had. A frame without a scene does not count. Gives
  // whether there is another scale from now on.
  bool Add(const Frame &f, float scale, double rate) {
    if (!(f.gpu > 0) || !(f.interval > 0) || f.interval > 250 || !(rate > 0) || scale != Scale())
      return false;  // Of a menu, of loading or of before the last change.
    const double interval = std::max(f.interval, 0.5), seconds = interval / 1000;
    since_ += seconds;
    if (!known_) {
      known_ = true;
      gpu_ = f.gpu;
      interval_ = interval;
      wait_ = f.wait;
    }
    // A single long frame counts for no more than twice the mean.
    const double share = 1 - std::exp(-interval / 250);
    gpu_ += (std::min(f.gpu, gpu_ * 2) - gpu_) * share;
    interval_ += (std::min(interval, interval_ * 2) - interval_) * share;
    wait_ += (std::min({f.wait, interval, wait_ * 2 + 1}) - wait_) * share;
    if ((settle_ -= seconds) > 0)
      return false;
    const double budget = 1000 / rate;
    // A frame can not be faster than the processor is, so the graphics card has that time too.
    const double goal = std::max(budget, interval_ - wait_);
    const bool waits = wait_ > std::max(0.3, 0.05 * interval_);
    late_ = waits && interval_ > 1.05 * goal ? late_ + seconds : 0;
    if (late_ > (interval_ > 1.2 * goal ? 0.1 : 0.4) && step_ + 1 < kSteps.size()) {
      size_t to = step_ + 1;
      while (to + 1 < kSteps.size() && At(to) > 0.95 * goal)
        ++to;
      // It did not stay large for long, so the next try comes later.
      const bool failed = larger_ && since_ < 20;
      patience_ = failed ? std::min(patience_ * 2, 60.0) : std::max(patience_ / 2, kPatience);
      larger_ = false;
      Change(to);
      return true;
    }
    // Larger again where there is time for it. Where the graphics card seems to need all of its
    // time and yet nothing waits for it, that can be its low clock, so it is tried once in a while.
    const bool free = step_ > 0 && wait_ < 0.02 * interval_;
    idle_ = free && At(step_ - 1) < 0.88 * goal ? idle_ + seconds : 0;
    probe_ = free ? probe_ + seconds : 0;
    if (idle_ > patience_ || probe_ > patience_ * 4) {
      size_t to = step_ - 1;
      while (to > 0 && At(to - 1) < 0.84 * goal)
        --to;
      larger_ = true;
      Change(to);
      return true;
    }
    return false;
  }

private:
  // What a frame would need with another step. A part of it does not depend on that.
  double At(size_t step) const {
    const double size = double(kSteps[step_]) / kSteps[step];
    return gpu_ * (0.25 + 0.75 * size * size);
  }
  void Change(size_t step) {
    step_ = step;
    since_ = 0;
    Forget();
    settle_ = 0.15;  // Until frames with it are finished.
  }
  static constexpr size_t kStart = 11;
  static constexpr double kPatience = 1;
  size_t step_ = kStart;
  double gpu_ = 0, interval_ = 0, wait_ = 0;
  double late_ = 0, idle_ = 0, probe_ = 0, since_ = 0, settle_ = 1, patience_ = kPatience;
  bool known_ = false, larger_ = false;
};

}  // namespace ironman::d3d12
