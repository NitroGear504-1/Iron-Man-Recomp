// SPDX-License-Identifier: GPL-3.0-only
// Grass that gets thinner with distance. Apart from the title, so that it can be tested.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace ironman {

// Each plant is in one of these groups for good. The last one ends nearest to the camera.
inline constexpr uint32_t kGrassGroups = 3;

// Where the plants of a group begin to shrink, and where they are gone, as parts of the
// distance at which there is no grass at all.
struct GrassFade {
  float start, end;
};
inline constexpr std::array<GrassFade, kGrassGroups> kGrassFades{
    {{0.75f, 1.0f}, {0.6f, 0.84f}, {0.48f, 0.68f}}};

// By where a plant is, so it stays in its group when the ground around it is made anew.
inline uint32_t GrassGroup(uint32_t x, uint32_t z) {
  uint32_t h = x * 0x9E3779B1u ^ (z * 0x85EBCA77u + 0x27D4EB2Fu);
  h = (h ^ h >> 15) * 0x2C1B3C6Du;
  h = (h ^ h >> 12) * 0x297A2D39u;
  return uint32_t(uint64_t(h ^ h >> 15) * kGrassGroups >> 32);
}

// The first of `count` plants, which are in the order of their groups, that is in `group` or
// a later one.
template <typename GroupOf>
uint32_t GrassGroupStart(uint32_t count, uint32_t group, GroupOf group_of) {
  uint32_t low = 0, high = count;
  while (low < high) {
    const uint32_t middle = low + (high - low) / 2;
    if (group_of(middle) < group)
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

// What is drawn of a patch: some of its plants, and how they shrink.
struct GrassPart {
  uint32_t first = 0, count = 0;
  float start = 0, slope = 0;
};
struct GrassParts {
  std::array<GrassPart, kGrassGroups> part;
  uint32_t count = 0;
};

// Of a patch with its center at `distance` from the camera, when grass ends at `reach`.
template <typename GroupOf>
GrassParts ChooseGrass(uint32_t count, float distance, float radius, float reach,
                       GroupOf group_of) {
  constexpr float kSpare = 2.0f;  // Plants reach out of their patch.
  const float nearest = distance - radius - kSpare, farthest = distance + radius + kSpare;
  GrassParts parts;
  uint32_t first = 0;
  bool whole = false;
  for (uint32_t group = 0; group < kGrassGroups; ++group) {
    const float start = kGrassFades[group].start * reach, end = kGrassFades[group].end * reach;
    if (nearest >= end) break;  // So are the groups after this one.
    const uint32_t next =
        group + 1 < kGrassGroups ? GrassGroupStart(count, group + 1, group_of) : count;
    if (next == first) continue;
    // Groups that are not smaller anywhere in the patch are one draw.
    const bool full = farthest <= start;
    if (whole && full) {
      parts.part[parts.count - 1].count += next - first;
    } else {
      parts.part[parts.count++] = {first, next - first, start, 1.0f / (end - start)};
      whole = full;
    }
    first = next;
  }
  return parts;
}

// How far there can be grass. Only patches of the two finest levels have some, and those are
// made for where the camera was. So the distance to that place is missing in front of it.
class GrassReach {
 public:
  static constexpr float kFarthest = 110.0f, kLeast = 0.3f, kSafe = 0.95f;

  struct Place {
    float x = 0, y = 0, z = 0;
  };
  // The ground was made for this place. What was there before can be in use until all is done.
  void Made(const Place& place) {
    before_ = known_ ? made_ : place;
    made_ = place;
    known_ = true;
  }
  void Forget() { known_ = false, reach_ = 0; }
  // `covered` is how far patches with grass go from where they were made for.
  float Update(const Place& camera, float covered, float seconds) {
    if (!known_ || !(covered > 0)) return reach_ = 0;
    const float away = std::max(Away(camera, made_), Away(camera, before_));
    const float wanted =
        std::min(kFarthest, std::max(kLeast * covered, kSafe * covered - away));
    // At once when it gets less, and slowly when it grows, which is seen otherwise.
    if (!(reach_ > 0) || wanted <= reach_)
      reach_ = wanted;
    else
      reach_ += (wanted - reach_) * (1 - std::exp(-2.0f * std::clamp(seconds, 0.0f, 0.1f)));
    return reach_;
  }

 private:
  static float Away(const Place& a, const Place& b) {
    return std::max({std::fabs(a.x - b.x), std::fabs(a.z - b.z), std::fabs(a.y - b.y) * 0.5f});
  }
  Place made_, before_;
  float reach_ = 0;
  bool known_ = false;
};

}  // namespace ironman
