// SPDX-License-Identifier: GPL-3.0-only
// When the graphics card gets each frame. It is shown as soon as that is done with it, at least
// with a display that waits for frames. Some frames take a few milliseconds longer to record than
// the others, and these would come late and the next ones early: everything jumps for a moment,
// while the time from frame to frame that is measured before all that stays the same. So a frame
// that is recorded early waits until the same time after its start as the later ones need.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace ironman::d3d12 {

// All times are in milliseconds.
class EvenSubmit {
public:
  // `start` is when the frame came to be recorded, `ready` is now, and `waited` is how long it
  // waited for the graphics card. Gives how long to wait until the card gets it.
  double Hold(double start, double ready, double waited) {
    const double interval = start - start_;
    start_ = start;
    // Loading, a menu or another frame rate: what was measured says nothing any more.
    if (!(interval > 0) || interval > 100) {
      Begin(start, kFirst);
      return 0;
    }
    if (std::abs(interval - period_) > 0.3 * period_) {
      if (++other_ > 3) {
        Begin(start, interval);
        return 0;
      }
    } else {
      other_ = 0;
      period_ += 0.05 * (interval - period_);
    }
    // When it would have started if all frames were as long as each other.
    even_ += period_;
    const double off = start - even_;
    even_ += std::abs(off) > 0.3 * period_ ? off : 0.1 * off;
    waited_ += 0.1 * (std::min(waited, 20.0) - waited_);

    taken_[count_++ % taken_.size()] = ready - even_;
    const size_t known = std::min(count_, taken_.size());
    auto sorted = taken_;
    const auto end = sorted.begin() + std::ptrdiff_t(known), middle = sorted.begin() + std::ptrdiff_t(known / 2);
    std::nth_element(sorted.begin(), middle, end);
    const double usual = *middle, longest = *std::max_element(middle, end);
    // No longer than there is time for, or the title would have to wait too.
    const double wanted = std::min({longest, usual + kMost, kShare * period_});
    after_ = known == 1 ? wanted : after_ + std::clamp(wanted - after_, -0.03, 0.15);
    // When the graphics card is what takes long, it always has a frame waiting for it, and it
    // must not run out of them.
    if (known < kFew || waited_ > 0.5)
      return 0;
    return std::clamp(even_ + after_ - ready, 0.0, kMost * 2);
  }

private:
  void Begin(double start, double period) {
    period_ = period;
    even_ = start;
    count_ = 0;
    other_ = 0;
  }
  static constexpr double kFirst = 1000.0 / 60, kMost = 4, kShare = 0.8;
  static constexpr size_t kFew = 20;
  std::array<double, 120> taken_{};
  size_t count_ = 0;
  int other_ = 0;
  double start_ = -1e9, even_ = 0, period_ = kFirst, after_ = 0, waited_ = 0;
};

}  // namespace ironman::d3d12
