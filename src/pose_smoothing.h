// SPDX-License-Identifier: GPL-3.0-only
// The hero's animations in the air do not end quite as they begin, and some poses follow
// others at once: the flaps on his legs turn by 5 degrees in a single frame every two
// seconds. More frames make that easier to see. This finds a bone that turns or moves much
// more in one frame than in those before, keeps it where it was, and lets it go to its new
// place over kLength, or over kLongLength when they come one after another.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace ironman {

using Rows = std::array<std::array<float, 3>, 3>;
using Offset = std::array<float, 3>;

inline Rows Multiply(const Rows& a, const Rows& b) {
  Rows out{};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      for (int k = 0; k < 3; ++k) out[r][c] += a[r][k] * b[k][c];
  return out;
}
// The other way round, for matrices that only turn.
inline Rows Inverse(const Rows& a) {
  Rows out;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) out[r][c] = a[c][r];
  return out;
}
// A turn as its axis, as long as its angle. For the small ones of a jump, less than half a
// turn.
inline Offset ToAxis(const Rows& m) {
  const Offset twice = {m[1][2] - m[2][1], m[2][0] - m[0][2], m[0][1] - m[1][0]};
  const float sine = std::sqrt(twice[0] * twice[0] + twice[1] * twice[1] + twice[2] * twice[2]) / 2;
  const float angle = std::atan2(sine, (m[0][0] + m[1][1] + m[2][2] - 1) / 2);
  const float scale = sine > 1e-6f ? angle / (2 * sine) : 0.5f;
  return {twice[0] * scale, twice[1] * scale, twice[2] * scale};
}
inline Rows FromAxis(const Offset& v) {
  const float angle = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (angle < 1e-7f) return {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
  const float x = v[0] / angle, y = v[1] / angle, z = v[2] / angle;
  const float c = std::cos(angle), s = std::sin(angle), t = 1 - c;
  return {{{t * x * x + c, t * x * y + s * z, t * x * z - s * y},
           {t * x * y - s * z, t * y * y + c, t * y * z + s * x},
           {t * x * z + s * y, t * y * z - s * x, t * z * z + c}}};
}
inline float Length(const Offset& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

class SmoothBone {
 public:
  // Changes the turn and the place of a bone, `step` seconds after the last ones. Looks for
  // jumps only if `find`. Returns the degrees of a jump, or 0.
  float Update(Rows& turn, Offset& place, float step, bool find) {
    if (!(step > 0)) return 0;
    float jump = 0;
    if (count_ > 0) {
      const float turned = Length(ToAxis(Multiply(Inverse(last_turn_), turn)));
      Offset way;
      for (int k = 0; k < 3; ++k) way[k] = place[k] - last_place_[k];
      const float moved = Length(way);
      if (find && count_ > 3 &&
          (IsJump(turned, turns_, step, 0.017f) || IsJump(moved, moves_, step, 0.005f))) {
        // From where the player saw it last.
        turn_ = ToAxis(Multiply(Inverse(turn), shown_turn_));
        for (int k = 0; k < 3; ++k) place_[k] = shown_place_[k] - place[k];
        time_ = 0;
        length_ = since_ < kSoon ? kLongLength : kLength;
        since_ = 0;
        jump = std::max(turned * 57.29578f, 0.01f);
        // Another pose altogether, which the title wanted at once.
        if (Length(turn_) > 1.2f || Length(place_) > 0.5f) time_ = length_;
      }
      turns_ = {turned / step, turns_[0], turns_[1]};
      moves_ = {moved / step, moves_[0], moves_[1]};
    }
    count_ = std::min(count_ + 1, 100);
    last_turn_ = turn;
    last_place_ = place;
    since_ += step;
    if (time_ < length_) {
      const float t = time_ / length_, part = (1 - t) * (1 - t) * (1 + 2 * t);
      turn = Multiply(turn, FromAxis({turn_[0] * part, turn_[1] * part, turn_[2] * part}));
      for (int k = 0; k < 3; ++k) place[k] += place_[k] * part;
      time_ += step;
    }
    shown_turn_ = turn;
    shown_place_ = place;
    return jump;
  }

 private:
  static constexpr float kLength = 0.12f, kLongLength = 0.25f, kSoon = 0.4f;
  static bool IsJump(float now, const std::array<float, 3>& speeds, float step, float least) {
    return now > least && now > 3 * std::max({speeds[0], speeds[1], speeds[2]}) * step + least * 0.6f;
  }
  Rows last_turn_{}, shown_turn_{};
  Offset last_place_{}, shown_place_{}, turn_{}, place_{};
  std::array<float, 3> turns_{}, moves_{};
  float time_ = kLength, length_ = kLength, since_ = 1;
  int count_ = 0;
};

// The last pose of a loop is the one before the first. The title goes from the last to the first
// at once, so all that should take 1/30 s is done in a single frame: in the hero's walk the foot
// of every second step jumps 15 cm. This goes on from how all bones moved until then, and lets
// them get to where the loop has them over kLength. Only where an animation has started again and
// all of the pose jumps with that: everything else that is fast is meant to be.
class SmoothLoop {
 public:
  void Begin() {
    for (Bone& bone : bones_) bone.set = false;
  }
  void Set(size_t index, const Rows& turn, const Offset& place, bool plain) {
    if (bones_.size() <= index) bones_.resize(index + 1);
    Bone& bone = bones_[index];
    bone.turn = turn;
    bone.place = place;
    bone.set = true;
    bone.plain = plain;
  }
  // After all bones of a frame that is `step` seconds long. `looped` is for a few frames after an
  // animation started again. Returns whether the bones have to be set once more.
  bool End(float step, bool looped) {
    if (!(step > 0)) return false;
    double turned = 0;
    for (const Bone& bone : bones_)
      if (bone.set && bone.known && bone.plain)
        turned += Length(ToAxis(Multiply(Inverse(bone.raw_turn), bone.turn)));
    const double speed = turned / step;
    const double usual = std::max({speeds_[0], speeds_[1], speeds_[2]});
    const bool start = looped && frames_ > 3 && turned > kLeast && speed > 1.6 * usual &&
                       turned - usual * step > kLeast;
    started_ = start;
    if (start) time_ = 0;
    const bool active = time_ < kLength;
    const float t = time_ / kLength, part = active ? (1 - t) * (1 - t) * (1 + 2 * t) : 0;
    for (Bone& bone : bones_) {
      if (!bone.set) {
        bone.known = false;
        continue;
      }
      bone.raw_turn = bone.turn;
      if (start) {
        bone.off_turn = bone.off_place = {};
        if (bone.plain && bone.known && bone.moving) {
          const float more = last_step_ > 0 ? step / last_step_ : 1;
          Offset way = ToAxis(Multiply(Inverse(bone.older_turn), bone.shown_turn));
          for (float& value : way) value *= more;
          const Rows next = Multiply(bone.shown_turn, FromAxis(way));
          bone.off_turn = ToAxis(Multiply(Inverse(bone.turn), next));
          for (size_t k = 0; k < 3; ++k)
            bone.off_place[k] = bone.shown_place[k] +
                                (bone.shown_place[k] - bone.older_place[k]) * more - bone.place[k];
          // What others hold on to starts again where the hero is.
          if (Length(bone.off_turn) > 1.2f || Length(bone.off_place) > 0.5f)
            bone.off_turn = bone.off_place = {};
        }
      }
      if (active && bone.plain) {
        const Offset& off = bone.off_turn;
        bone.turn = Multiply(bone.turn, FromAxis({off[0] * part, off[1] * part, off[2] * part}));
        for (size_t k = 0; k < 3; ++k) bone.place[k] += bone.off_place[k] * part;
      }
      bone.older_turn = bone.shown_turn;
      bone.older_place = bone.shown_place;
      bone.moving = bone.known;
      bone.shown_turn = bone.turn;
      bone.shown_place = bone.place;
      bone.known = bone.plain;
    }
    if (active) time_ += step;
    // The jump itself is not how fast the loop is.
    speeds_ = {start ? usual : speed, speeds_[0], speeds_[1]};
    last_step_ = step;
    frames_ = std::min(frames_ + 1, 100);
    return active;
  }
  bool Started() const { return started_; }
  size_t Count() const { return bones_.size(); }
  bool Has(size_t index) const { return bones_[index].set && bones_[index].plain; }
  const Rows& Turn(size_t index) const { return bones_[index].turn; }
  const Offset& Place(size_t index) const { return bones_[index].place; }
  void Forget() {
    bones_.clear();
    time_ = kLength;
    frames_ = 0;
    speeds_ = {};
  }

 private:
  static constexpr float kLength = 0.15f;
  static constexpr double kLeast = 0.15;  // Of all bones together, in radians.
  struct Bone {
    Rows turn{}, raw_turn{}, shown_turn{}, older_turn{};
    Offset place{}, shown_place{}, older_place{}, off_turn{}, off_place{};
    bool set = false, plain = false, known = false, moving = false;
  };
  std::vector<Bone> bones_;
  std::array<double, 3> speeds_{};
  float time_ = kLength, last_step_ = 0;
  int frames_ = 0;
  bool started_ = false;
};

}  // namespace ironman
