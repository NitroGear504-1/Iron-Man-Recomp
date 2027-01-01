// SPDX-License-Identifier: GPL-3.0-only
// Threads that take work from the one that reads the draws of the title. Where a level starts,
// over a thousand textures and meshes come in one frame, and that thread did all of it alone.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ironman::d3d12 {

class Helpers {
public:
  // Below this, asking for help takes longer than the copy.
  static constexpr size_t kLater = 32 << 10;
  ~Helpers() { Finish(); }
  void Start() {
    const unsigned cores = std::thread::hardware_concurrency();
    const unsigned count = cores >= 16 ? 5 : cores >= 12 ? 4 : cores >= 8 ? 3 : cores >= 6 ? 2
                                                                            : cores >= 4 ? 1 : 0;
    std::lock_guard lock(lock_);
    stop_ = false;
    for (unsigned i = 0; i < count; ++i)
      threads_.emplace_back([this] { Run(); });
  }
  // Does all that is left, and from then on each thread does its own.
  void Finish() {
    {
      std::lock_guard lock(lock_);
      stop_ = true;
    }
    changed_.notify_all();
    for (auto &thread : threads_)
      thread.join();
    threads_.clear();
  }

  size_t Threads() const { return threads_.size(); }

  // As memcpy. The thread that asks does its share, and all is done after this.
  void Copy(void *to, const void *from, size_t size) {
    if (size < 2 * kPiece || threads_.empty()) {
      std::memcpy(to, from, size);
      return;
    }
    auto copy = std::make_shared<Shared>();
    copy->to = static_cast<uint8_t *>(to);
    copy->from = static_cast<const uint8_t *>(from);
    copy->size = size;
    copy->pieces = (size + kPiece - 1) / kPiece;
    const size_t helpers = std::min(threads_.size(), copy->pieces - 1);
    {
      std::lock_guard lock(lock_);
      for (size_t i = 0; i < helpers; ++i)
        work_.push_front([copy] { copy->Do(); });
    }
    changed_.notify_all();
    copy->Do();
    for (size_t done; (done = copy->done.load(std::memory_order_acquire)) < copy->pieces;)
      copy->done.wait(done, std::memory_order_acquire);
  }
  // Does `work(from, to, piece)` for all parts of so many of the `count`, on several threads at
  // once. The thread that asks does its share, and all is done after this. What a part throws
  // comes out here. The parts have nothing to do with each other.
  template <class Work> void Each(size_t count, size_t part, const Work &work) {
    const size_t pieces = (count + part - 1) / part;
    Share(pieces, [&](size_t piece) {
      work(piece * part, std::min(count, (piece + 1) * part), piece);
    });
  }
  // Two things that have nothing to do with each other. `here` is done by this thread, as it
  // can need what only that has. It does the other one too if no thread came for that.
  template <class Here, class There> void Both(const Here &here, const There &there) {
    if (threads_.empty()) {
      here();
      there();
      return;
    }
    auto shared = std::make_shared<Pieces>();
    shared->count = 1;
    shared->work = [&](size_t) { there(); };
    {
      std::lock_guard lock(lock_);
      work_.push_front([shared] { shared->Do(); });
    }
    changed_.notify_one();
    std::exception_ptr failed;
    try {
      here();
    } catch (...) {
      failed = std::current_exception();
    }
    shared->Finish();
    if (failed)
      std::rethrow_exception(failed);
    if (shared->failed)
      std::rethrow_exception(shared->failed);
  }
  // Something that has to be done before the graphics card gets this frame, see Wait.
  void Later(uint64_t frame, std::function<void()> work) {
    if (threads_.empty()) {
      work();
      return;
    }
    auto &left = left_[frame % left_.size()];
    left.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard lock(lock_);
      work_.push_back([work = std::move(work), &left]() mutable {
        work();
        work = nullptr;  // With all that it kept.
        if (left.fetch_sub(1, std::memory_order_acq_rel) == 1)
          left.notify_all();
      });
    }
    changed_.notify_one();
  }
  void Wait(uint64_t frame) {
    auto &left = left_[frame % left_.size()];
    for (uint32_t count; (count = left.load(std::memory_order_acquire));)
      left.wait(count, std::memory_order_acquire);
  }
  // Something that only saves time later. One after the other, when nothing else is to be done.
  // Without threads it is not done at all, which this tells.
  bool Ahead(std::function<void()> work) {
    if (threads_.empty())
      return false;
    {
      std::lock_guard lock(lock_);
      ahead_.push_back(std::move(work));
    }
    changed_.notify_one();
    return true;
  }

private:
  static constexpr size_t kPiece = 128 << 10;
  // `work` is gone once all pieces are done. A thread that comes after that does not touch it.
  struct Pieces {
    std::function<void(size_t)> work;
    size_t count = 0;
    std::atomic<size_t> next{0}, done{0};
    std::mutex lock;
    std::exception_ptr failed;  // The first one.
    void Do() {
      for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;) {
        try {
          work(i);
        } catch (...) {
          std::lock_guard guard(lock);
          if (!failed)
            failed = std::current_exception();
        }
        if (done.fetch_add(1, std::memory_order_acq_rel) + 1 == count)
          done.notify_all();
      }
    }
    void Finish() {
      Do();
      for (size_t now; (now = done.load(std::memory_order_acquire)) < count;)
        done.wait(now, std::memory_order_acquire);
    }
  };
  template <class Work> void Share(size_t pieces, const Work &work) {
    if (pieces < 2 || threads_.empty()) {
      for (size_t i = 0; i < pieces; ++i)
        work(i);
      return;
    }
    auto shared = std::make_shared<Pieces>();
    shared->count = pieces;
    shared->work = [&work](size_t i) { work(i); };
    const size_t helpers = std::min(threads_.size(), pieces - 1);
    {
      std::lock_guard lock(lock_);
      for (size_t i = 0; i < helpers; ++i)
        work_.push_front([shared] { shared->Do(); });
    }
    changed_.notify_all();
    shared->Finish();
    if (shared->failed)
      std::rethrow_exception(shared->failed);
  }
  struct Shared {
    uint8_t *to = nullptr;
    const uint8_t *from = nullptr;
    size_t size = 0, pieces = 0;
    std::atomic<size_t> next{0}, done{0};
    void Do() {
      for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < pieces;) {
        const size_t at = i * kPiece;
        std::memcpy(to + at, from + at, std::min(kPiece, size - at));
        if (done.fetch_add(1, std::memory_order_acq_rel) + 1 == pieces)
          done.notify_all();
      }
    }
  };
  void Run() {
    std::unique_lock lock(lock_);
    for (;;) {
      changed_.wait(lock, [&] {
        return stop_ || !work_.empty() || (!ahead_.empty() && !busy_ahead_);
      });
      if (!work_.empty()) {
        auto work = std::move(work_.front());
        work_.pop_front();
        lock.unlock();
        work();
        work = nullptr;
        lock.lock();
      } else if (stop_) {
        return;
      } else if (!ahead_.empty() && !busy_ahead_) {
        auto work = std::move(ahead_.front());
        ahead_.pop_front();
        busy_ahead_ = true;
        lock.unlock();
        work();
        work = nullptr;
        lock.lock();
        busy_ahead_ = false;
        // Others slept while this one was at it.
        if (!ahead_.empty())
          changed_.notify_one();
      }
    }
  }
  std::mutex lock_;
  std::condition_variable changed_;
  std::deque<std::function<void()>> work_, ahead_;
  std::vector<std::thread> threads_;
  // Frames that are not with the graphics card yet are at most two.
  std::array<std::atomic<uint32_t>, 8> left_{};
  bool stop_ = false, busy_ahead_ = false;
};

}  // namespace ironman::d3d12
