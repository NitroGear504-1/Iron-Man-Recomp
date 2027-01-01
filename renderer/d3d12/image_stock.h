// SPDX-License-Identifier: GPL-3.0-only
// The images of the scene's size, for each size that Upscaling Quality > Auto has. Where memory
// is allocated or freed, the driver is slow for several frames, on all threads. So when the size
// changes, neither happens: the images of all sizes are in the same memory, which is as large as
// the largest of them needs. Only those of one size have anything in them at a time.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

namespace ironman::d3d12 {

class ImageStock {
public:
  using Image = Microsoft::WRL::ComPtr<ID3D12Resource>;
  using Size = std::pair<uint32_t, uint32_t>;

  // Most images are only of use within a frame. What the title reads of the last frame has to
  // last through a change, so that has two places and takes turns.
  enum Place : uint32_t { kWork, kEven, kOdd, kPlaces };
  struct Memory {
    std::array<uint64_t, kPlaces> bytes{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Heap>, kPlaces> heaps;
    uint64_t Total() const { return bytes[0] + bytes[1] + bytes[2]; }
  };

  // As CreateCommittedResource, for an image of the scene. `shared` tells whether it is in
  // memory that others had before. Then a target has to be cleared or discarded first.
  HRESULT Make(ID3D12Device *device, const D3D12_RESOURCE_DESC &desc, D3D12_RESOURCE_STATES state,
               const D3D12_CLEAR_VALUE *clear, Place place, bool &shared, REFIID id, void **to) {
    shared = false;
    Recipe recipe{desc, state, {}, place, {}};
    if (clear)
      recipe.clear = *clear;
    std::lock_guard lock(lock_);
    if (!size_.first)
      return Create(device, recipe, id, to);
    recipe.size = size_;
    if (counting_ || place == kWork) {
      Recipe part = PartOf(recipe);
      if (part.place == kOdd)
        part.place = kEven;
      Count(visit_, part);
      // As many as this size had at once is what the others need.
      const size_t wanted = Counted(visit_, part);
      while (Counted(wanted_, part) < wanted && Total(wanted_) < kMost)
        Count(wanted_, part);
    }
    for (auto &free : free_)
      if (free.first.Same(recipe)) {
        const HRESULT result = free.second->QueryInterface(id, to);
        std::swap(free, free_.back());
        free_.pop_back();
        shared = true;
        return result;
      }
    Image image;
    if (auto *heap = memory_.heaps[place].Get()) {
      auto &used = used_[size_][place];
      const auto info = device->GetResourceAllocationInfo(0, 1, &desc);
      const uint64_t at = Align(used, info.Alignment);
      if (info.SizeInBytes != UINT64_MAX && at + info.SizeInBytes <= memory_.bytes[place] &&
          SUCCEEDED(device->CreatePlacedResource(heap, at, &recipe.desc, recipe.state,
                                                 recipe.clear ? &*recipe.clear : nullptr,
                                                 IID_PPV_ARGS(&image)))) {
        // The memory stays for as long as the image does.
        image->SetPrivateDataInterface(kHeap, heap);
        used = at + info.SizeInBytes;
        shared = true;
      }
    }
    if (!image)
      if (const HRESULT result = Create(device, recipe, IID_PPV_ARGS(&image)); FAILED(result))
        return result;
    // What has no room is not kept for later: there is more memory from the next change on.
    if (shared || !memory_.Total())
      Mark(image.Get(), recipe, age_);
    return image->QueryInterface(id, to);
  }
  // Takes an image back that no object has any more. It has the state that it was made with, and
  // the graphics card may still be at frames with it: later ones come after them. False if it is
  // not one of these.
  bool Return(Image &image) {
    Tag tag;
    UINT bytes = sizeof(tag);
    if (!image || FAILED(image->GetPrivateData(kTag, &bytes, &tag)) || bytes != sizeof(tag))
      return false;
    std::lock_guard lock(lock_);
    if (tag.age != age_)
      return false;
    Recipe recipe{image->GetDesc(), tag.state, {}, tag.place, tag.size};
    if (tag.cleared)
      recipe.clear = tag.clear;
    free_.emplace_back(std::move(recipe), std::move(image));
    return true;
  }
  // Whether Return would take it.
  bool Keeps(ID3D12Resource *image) {
    Tag tag;
    UINT bytes = sizeof(tag);
    if (!image || FAILED(image->GetPrivateData(kTag, &bytes, &tag)) || bytes != sizeof(tag))
      return false;
    std::lock_guard lock(lock_);
    return tag.age == age_;
  }
  // From here on the scene has this size.
  void Begin(Size size) {
    std::lock_guard lock(lock_);
    if (size == size_)
      return;
    size_ = size;
    visit_.clear();
    counting_ = true;
  }
  // Of what the title reads, only what the scene has from its first frames on is counted. Later
  // ones may replace others.
  void SetCounting(bool on) {
    std::lock_guard lock(lock_);
    counting_ = on;
  }
  // The memory that a size needs, with some room for what comes later.
  Memory Needed(ID3D12Device *device, Size size) {
    std::lock_guard lock(lock_);
    Memory memory;
    for (const auto &[part, count] : wanted_) {
      const auto desc = RecipeOf(part, size).desc;
      const auto info = device->GetResourceAllocationInfo(0, 1, &desc);
      if (info.SizeInBytes != UINT64_MAX)
        memory.bytes[part.place] += Align(info.SizeInBytes, kBlock) * count;
    }
    for (auto &bytes : memory.bytes)
      if (bytes)
        bytes = Align(bytes + bytes / 16 + (uint64_t(8) << 20), kBlock);
    memory.bytes[kOdd] = memory.bytes[kEven];
    return memory;
  }
  bool Holds(const Memory &needed) {
    std::lock_guard lock(lock_);
    for (size_t i = 0; i < kPlaces; ++i)
      if (needed.bytes[i] > memory_.bytes[i])
        return false;
    return needed.Total() > 0;
  }
  // Allocates it, on any thread. Gives whether that worked.
  static bool Allocate(ID3D12Device *device, Memory &memory) {
    for (size_t i = 0; i < kPlaces; ++i) {
      if (!memory.bytes[i])
        continue;
      D3D12_HEAP_DESC desc{};
      desc.SizeInBytes = memory.bytes[i];
      desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
      desc.Alignment = kBlock;
      desc.Flags = D3D12_HEAP_FLAG_NONE;
      if (FAILED(device->CreateHeap(&desc, IID_PPV_ARGS(&memory.heaps[i]))))
        return false;
    }
    return true;
  }
  // From here on images are in this memory. Gives what was free, which frames may still use.
  std::vector<Image> Take(Memory memory) {
    std::vector<Image> old;
    std::lock_guard lock(lock_);
    ++age_;
    for (auto &free : free_)
      old.push_back(std::move(free.second));
    free_.clear();
    used_.clear();
    memory_ = std::move(memory);
    return old;
  }
  // When the images are all made again for another reason, or there is no memory for more than
  // one size. Only with nothing in flight.
  void Forget() {
    std::lock_guard lock(lock_);
    ++age_;
    free_.clear();
    used_.clear();
    memory_ = {};
    visit_.clear();
    wanted_.clear();
    counting_ = true;
  }

private:
  static constexpr size_t kMost = 96;
  static constexpr uint32_t kWhole = 1 << 16;
  static constexpr uint64_t kBlock = 64 << 10;
  static constexpr GUID kTag{0x5b0e0a52, 0x8f6c, 0x4f0e,
                             {0x9d, 0x1b, 0x27, 0x6a, 0x41, 0x93, 0xc8, 0x55}};
  static constexpr GUID kHeap{0x1f3c6b7e, 0x22d4, 0x4a81,
                              {0xb6, 0x0c, 0x58, 0x13, 0xe7, 0x9a, 0x4d, 0x20}};
  static uint64_t Align(uint64_t size, uint64_t to) { return (size + to - 1) / to * to; }
  struct Recipe {
    D3D12_RESOURCE_DESC desc{};
    D3D12_RESOURCE_STATES state{};
    std::optional<D3D12_CLEAR_VALUE> clear;
    Place place = kWork;
    Size size{};  // That of the scene. Another one can have the same image elsewhere.
    bool Same(const Recipe &other) const {
      const auto &a = desc, &b = other.desc;
      return a.Width == b.Width && a.Height == b.Height && a.Format == b.Format &&
             a.Flags == b.Flags && a.MipLevels == b.MipLevels &&
             a.DepthOrArraySize == b.DepthOrArraySize && a.Dimension == b.Dimension &&
             a.SampleDesc.Count == b.SampleDesc.Count && state == other.state &&
             place == other.place && size == other.size &&
             clear.has_value() == other.clear.has_value() &&
             (!clear || (clear->Format == other.clear->Format &&
                         !std::memcmp(clear->Color, other.clear->Color, sizeof(clear->Color))));
    }
  };
  // What an image has of itself, to come back.
  struct Tag {
    uint64_t age = 0;
    D3D12_RESOURCE_STATES state{};
    Place place = kWork;
    Size size{};
    uint32_t cleared = 0;
    D3D12_CLEAR_VALUE clear{};
  };
  using Counts = std::vector<std::pair<Recipe, size_t>>;
  static void Count(Counts &counts, const Recipe &recipe) {
    for (auto &[other, count] : counts)
      if (other.Same(recipe)) {
        ++count;
        return;
      }
    counts.emplace_back(recipe, 1);
  }
  static size_t Counted(const Counts &counts, const Recipe &recipe) {
    for (const auto &[other, count] : counts)
      if (other.Same(recipe))
        return count;
    return 0;
  }
  static size_t Total(const Counts &counts) {
    size_t total = 0;
    for (const auto &[part, count] : counts)
      total += count;
    return total;
  }
  // With its size as a part of the scene's: all, a half or less.
  Recipe PartOf(Recipe recipe) const {
    recipe.desc.Width = (recipe.desc.Width * kWhole + size_.first / 2) / size_.first;
    recipe.desc.Height =
        UINT((uint64_t(recipe.desc.Height) * kWhole + size_.second / 2) / size_.second);
    recipe.size = {};
    return recipe;
  }
  static Recipe RecipeOf(Recipe recipe, Size size) {
    recipe.desc.Width =
        std::max<uint64_t>(1, (recipe.desc.Width * size.first + kWhole / 2) / kWhole);
    recipe.desc.Height = std::max(
        1u, UINT((uint64_t(recipe.desc.Height) * size.second + kWhole / 2) / kWhole));
    return recipe;
  }
  static void Mark(ID3D12Resource *image, const Recipe &recipe, uint64_t age) {
    Tag tag;
    tag.age = age;
    tag.state = recipe.state;
    tag.place = recipe.place;
    tag.size = recipe.size;
    tag.cleared = recipe.clear.has_value();
    if (recipe.clear)
      tag.clear = *recipe.clear;
    image->SetPrivateData(kTag, sizeof(tag), &tag);
  }
  static HRESULT Create(ID3D12Device *device, const Recipe &recipe, REFIID id, void **to) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &recipe.desc, recipe.state,
                                           recipe.clear ? &*recipe.clear : nullptr, id, to);
  }
  std::mutex lock_;
  Size size_{};
  uint64_t age_ = 1;
  bool counting_ = true;
  std::vector<std::pair<Recipe, Image>> free_;
  Memory memory_;
  std::map<Size, std::array<uint64_t, kPlaces>> used_;
  Counts visit_, wanted_;
};

}  // namespace ironman::d3d12
