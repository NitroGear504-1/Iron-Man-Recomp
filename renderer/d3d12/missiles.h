// SPDX-License-Identifier: GPL-3.0-only
// Settings > Graphics > Enhanced Lighting: which of the things in the scene are missiles in
// flight, for lamps.h. Most of these have only smoke behind them, which gives off no light. But
// nothing else is long and thin and goes fast the way that it points. guest_driver.cpp finds
// what has that form, and this follows it from frame to frame.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ironman::d3d12 {

class Missiles {
public:
  using Place = std::array<double, 3>;
  // Something long and thin: its two ends in the world, and the name of its mesh.
  struct Shape {
    uint64_t name = 0;
    Place from{}, to{};
  };
  struct Missile {
    uint64_t id = 0;
    Place tail{}, way{};
    double length = 0, speed = 0;
    bool fresh = false;  // Not one of the last frame.
  };

  // All that fly now. `eye` is the camera, and `seconds` the time since the last call.
  const std::vector<Missile> &Follow(const std::vector<Shape> &shapes, const Place &eye,
                                     double seconds) {
    seconds = std::clamp(seconds, 0.0005, 1.0);
    flying_.clear();
    std::unordered_map<uint64_t, std::vector<size_t>> named;
    for (size_t i = 0; i < tracks_.size(); ++i) {
      tracks_[i].found = false;
      tracks_[i].waited += seconds;
      tracks_[i].unseen += seconds;
      named[tracks_[i].name].push_back(i);
    }
    // First those that are where they should be, so that one that starts from beside others
    // does not take their place.
    std::vector<bool> done(shapes.size());
    std::vector<Track> fresh;
    for (const bool any : {false, true})
      for (size_t i = 0; i < shapes.size(); ++i) {
        if (done[i])
          continue;
        const auto &shape = shapes[i];
        const Place at = Middle(shape);
        Track *best = nullptr;
        double nearest = 1e9;
        if (const auto same = named.find(shape.name); same != named.end())
          for (const size_t t : same->second) {
            auto &track = tracks_[t];
            if (track.found)
              continue;
            Place expected = track.at;
            for (size_t k = 0; k < 3; ++k)
              expected[k] += track.speed[k] * track.waited;
            // The scene can also stand still, as in a menu or where two frames show the same.
            const double off = std::min(Off(expected, at), Off(track.at, at));
            const double most = !any             ? 0.1
                                : track.judged   ? 0.3 + 80 * std::min(track.waited, 0.1)
                                                 : 0.3 + 350 * std::min(track.waited, 0.05);
            if (off < most && off < nearest) {
              nearest = off;
              best = &track;
            }
          }
        if (best) {
          Move(*best, shape, at, eye);
          done[i] = true;
        } else if (any && fresh.size() + tracks_.size() < 2048) {
          Track track;
          track.name = shape.name;
          track.id = ++last_id_;
          track.at = at;
          for (size_t k = 0; k < 3; ++k)
            track.seen[k] = at[k] - eye[k];
          fresh.push_back(track);
        }
      }
    std::erase_if(tracks_, [](const Track &track) { return track.unseen > 0.3; });
    tracks_.insert(tracks_.end(), fresh.begin(), fresh.end());
    return flying_;
  }
  void Forget() { tracks_.clear(); }

private:
  struct Track {
    uint64_t name = 0, id = 0;
    Place at{}, seen{}, speed{};  // `seen` is from the camera.
    double waited = 0, unseen = 0;  // Since it moved, and since it was there.
    uint32_t good = 0;
    bool found = false, judged = false, flies = false, told = false;
  };
  static double Off(const Place &a, const Place &b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
  }
  static Place Middle(const Shape &shape) {
    Place at;
    for (size_t k = 0; k < 3; ++k)
      at[k] = (shape.from[k] + shape.to[k]) / 2;
    return at;
  }
  void Move(Track &track, const Shape &shape, const Place &at, const Place &eye) {
    track.found = true;
    track.unseen = 0;
    const double length = std::max(Off(shape.from, shape.to), 1e-6);
    const double off = Off(track.at, at);
    if (off > 0.03) {
      Place seen, speed;
      for (size_t k = 0; k < 3; ++k) {
        seen[k] = at[k] - eye[k];
        speed[k] = (at[k] - track.at[k]) / track.waited;
      }
      // After a while without a move, how long this one took is not known.
      if (track.waited < 0.25) {
        const double fast = off / track.waited, beside = Off(seen, track.seen) / track.waited;
        double along = 0;
        for (size_t k = 0; k < 3; ++k)
          along += (at[k] - track.at[k]) * (shape.to[k] - shape.from[k]) / (off * length);
        // What stays where it is for the camera belongs to what the camera follows.
        if (fast > 30 && fast < 600 && std::abs(along) > 0.85 && (track.flies || beside > 8))
          ++track.good;
        else
          track.good = 0;
        track.speed = speed;
        track.judged = true;
        if (track.good >= 2)
          track.flies = true;
        else if (fast < 12)
          track.flies = false;
      }
      track.at = at;
      track.seen = seen;
      track.waited = 0;
    }
    if (!track.flies)
      return;
    Missile missile;
    missile.id = track.id;
    missile.length = length;
    missile.speed = std::hypot(track.speed[0], track.speed[1], track.speed[2]);
    double ahead = 0;
    for (size_t k = 0; k < 3; ++k) {
      missile.way[k] = (shape.to[k] - shape.from[k]) / length;
      ahead += missile.way[k] * track.speed[k];
    }
    missile.tail = ahead >= 0 ? shape.from : shape.to;
    if (ahead < 0)
      for (double &value : missile.way)
        value = -value;
    missile.fresh = !track.told;
    track.told = true;
    flying_.push_back(missile);
  }

  std::vector<Track> tracks_;
  std::vector<Missile> flying_;
  uint64_t last_id_ = 0;
};

}  // namespace ironman::d3d12
