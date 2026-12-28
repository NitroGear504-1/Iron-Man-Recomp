// SPDX-License-Identifier: GPL-3.0-only
// The title stops drawing the scenery of a frame after 800 pieces. It draws by
// material and not by distance, so what is left out can be right at the camera.
#pragma once

#include <cstdint>
#include <vector>

namespace ironman {

inline constexpr uint32_t kPiecesPerPass = 800;

// Draws everything, in as many passes as the title's limit needs. The scene has
// the number of materials at 12 and their list, {key, material}, at 16. A
// material has the number of its pieces at 44. See-through objects are in a list
// at 100, their number is at 104, and each has the number of its pieces at 320.
// draw() is the title's function, which empties the see-through list. Returns
// the number of pieces.
template <typename Load, typename Store, typename Draw>
uint32_t DrawScenery(uint32_t scene, Load load, Store store, Draw draw) {
  const uint32_t materials = load(scene + 12), list = load(scene + 16);
  const uint32_t objects = load(scene + 100), object_count = load(scene + 104);
  static thread_local std::vector<uint32_t> counts;
  counts.assign(materials, 0);
  uint32_t total = 0;
  const auto count_at = [&](uint32_t i) { return load(list + 8 * i + 4) + 44; };
  for (uint32_t i = 0; i < materials; ++i) total += counts[i] = load(count_at(i));
  const auto pieces = [&](uint32_t i) { return load(load(objects + 4 * i) + 320); };
  for (uint32_t i = 0; i < object_count; ++i) total += pieces(i);
  if (total <= kPiecesPerPass) {
    draw();
    return total;
  }

  for (uint32_t i = 0; i < materials; ++i) store(count_at(i), 0);
  store(scene + 104, 0);
  // The title compares before each material, so one that starts below the limit
  // is drawn whole.
  for (uint32_t next = 0; next < materials;) {
    const uint32_t first = next;
    for (uint32_t sum = 0; next < materials && sum < kPiecesPerPass; ++next) {
      store(count_at(next), counts[next]);
      sum += counts[next];
    }
    draw();
    for (uint32_t i = first; i < next; ++i) store(count_at(i), 0);
  }
  for (uint32_t next = 0; next < object_count;) {
    const uint32_t first = next;
    for (uint32_t sum = 0; next < object_count && sum < kPiecesPerPass; ++next)
      sum += pieces(next);
    store(scene + 100, objects + 4 * first);
    store(scene + 104, next - first);
    draw();
  }
  store(scene + 100, objects);
  for (uint32_t i = 0; i < materials; ++i) store(count_at(i), counts[i]);
  return total;
}

}  // namespace ironman
