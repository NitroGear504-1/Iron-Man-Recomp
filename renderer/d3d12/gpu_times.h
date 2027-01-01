// SPDX-License-Identifier: GPL-3.0-only
// How long the GPU takes for the parts of ray tracing and of the lights, for gpu-times.txt in the
// logs: the mean of 600 frames for each part, in milliseconds.
#pragma once

// Part of native_d3d12.cpp, which has the helpers and headers that this uses.

class GpuTimes {
public:
  void Start(ID3D12Device *device, uint64_t frequency, const std::filesystem::path &output) {
    frequency_ = double(frequency);
    output_ = output;
    try {
      const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kSlots * kMost * 2, 0};
      Check(device->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries_)), "Queries for times");
      buffer_ = Buffer(device, kSlots * kMost * 16, D3D12_HEAP_TYPE_READBACK,
                       D3D12_RESOURCE_STATE_COPY_DEST);
      const D3D12_RANGE all{0, kSlots * kMost * 16};
      void *mapped = nullptr;
      Check(buffer_->Map(0, &all, &mapped), "Times");
      ticks_ = static_cast<const uint64_t *>(mapped);
    } catch (const std::exception &) {
      queries_.Reset();  // Only the log goes without them.
    }
  }
  void Release() {
    queries_.Reset();
    buffer_.Reset();
    ticks_ = nullptr;
  }
  // After the last frame with this slot is done.
  void Begin(uint32_t slot, size_t lights) {
    if (!queries_ || slot >= kSlots)
      return;
    slot_ = slot;
    for (uint32_t i = 0; i < names_[slot].size(); ++i) {
      const uint64_t *at = ticks_ + (slot * kMost + i) * 2;
      if (at[1] > at[0]) {
        auto &sum = sums_[names_[slot][i]];
        sum.first += double(at[1] - at[0]) / frequency_ * 1000;
        ++sum.second;
      }
    }
    names_[slot].clear();
    lights_ += lights;
    if (++frames_ < 600)
      return;
    if (!sums_.empty() && notes_++ < 400) {
      std::ofstream file(output_ / "gpu-times.txt", std::ios::app);
      file << std::fixed << std::setprecision(2) << "lights " << double(lights_) / 600;
      for (const auto &[name, sum] : sums_)
        file << "  " << name << ' ' << sum.first / 600;
      file << '\n';
    }
    sums_.clear();
    frames_ = 0;
    lights_ = 0;
  }
  // Runs `part` and times it. The parts are not inside each other.
  template <class Part>
  // `list` can be another one after the part, where that is recorded on several threads.
  void Time(const ComPtr<ID3D12GraphicsCommandList> &list, const char *name, Part &&part) {
    const bool timed = queries_ && names_[slot_].size() < kMost;
    const uint32_t at = (slot_ * kMost + uint32_t(names_[slot_].size())) * 2;
    if (timed)
      list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at);
    part();
    if (!timed)
      return;
    names_[slot_].push_back(name);
    list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at + 1);
    list->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at, 2, buffer_.Get(),
                           uint64_t(at) * 8);
  }
  // A frame that Direct3D refused.
  void LoseFrame() { names_[slot_].clear(); }

private:
  static constexpr uint32_t kSlots = 4, kMost = 24;
  ComPtr<ID3D12QueryHeap> queries_;
  ComPtr<ID3D12Resource> buffer_;
  const uint64_t *ticks_ = nullptr;
  std::array<std::vector<std::string>, kSlots> names_;
  std::map<std::string, std::pair<double, uint32_t>> sums_;
  std::filesystem::path output_;
  double frequency_ = 1;
  uint64_t lights_ = 0;
  uint32_t slot_ = 0, frames_ = 0, notes_ = 0;
};
