// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>

// Local, version/adapter-specific native PSO warmup data. Raw pointers are
// never persisted. Guest shader bytes and a checked POD descriptor reconstruct
// each entry before the title starts; writes happen away from the PM4 thread.
class NativePipelineCache {
  static uint64_t Hash(const void *data, size_t size) {
    return rex::HashXXH3(
        std::span<const uint8_t>(static_cast<const uint8_t *>(data), size));
  }
  struct Header {
    uint64_t magic = 0x364f53504d4e5249ull, key = 0, checksum = 0;
    uint32_t version = 1,
             descriptor_size = sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC);
    uint32_t vs = 0, ps = 0, gs = 0, cached = 0;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
  };
  struct Write {
    std::filesystem::path path;
    std::vector<uint8_t> bytes;
  };
  std::filesystem::path folder;
  std::mutex mutex;
  std::condition_variable ready;
  std::vector<Write> pending;
  std::thread writer;
  bool stop = false;
  static constexpr size_t MaxEntry = 16 * 1024 * 1024;

public:
  ~NativePipelineCache() { Finish(); }
  void Open(const std::filesystem::path &path) {
    stop = false;
    folder = path;
    std::filesystem::create_directories(folder);
    writer = std::thread([this] {
      for (;;) {
        std::vector<Write> batch;
        {
          std::unique_lock lock(mutex);
          ready.wait(lock, [&] { return stop || !pending.empty(); });
          batch.swap(pending);
          if (batch.empty() && stop)
            return;
        }
        for (auto &entry : batch) {
          std::ofstream file(entry.path, std::ios::binary | std::ios::trunc);
          file.write(reinterpret_cast<const char *>(entry.bytes.data()),
                     entry.bytes.size());
        }
      }
    });
  }
  void Finish() {
    if (writer.joinable()) {
      {
        std::lock_guard lock(mutex);
        stop = true;
      }
      ready.notify_one();
      writer.join();
    }
  }
  void Store(uint64_t key, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &desc,
             ID3D12PipelineState *pipeline) {
    if (folder.empty())
      return;
    Header header{};
    header.key = key;
    header.desc = desc;
    Microsoft::WRL::ComPtr<ID3DBlob> cached;
    pipeline->GetCachedBlob(&cached);
    header.vs = uint32_t(desc.VS.BytecodeLength);
    header.ps = uint32_t(desc.PS.BytecodeLength);
    header.gs = uint32_t(desc.GS.BytecodeLength);
    header.cached = cached ? uint32_t(cached->GetBufferSize()) : 0;
    const size_t total =
        size_t(header.vs) + header.ps + header.gs + header.cached;
    if (total > MaxEntry)
      return;
    Write entry;
    entry.path = folder / (std::to_string(key) + ".pso");
    entry.bytes.resize(sizeof(header) + total);
    size_t offset = sizeof(header);
    auto append = [&](const void *data, size_t size) {
      if (size)
        std::memcpy(entry.bytes.data() + offset, data, size);
      offset += size;
    };
    append(desc.VS.pShaderBytecode, header.vs);
    append(desc.PS.pShaderBytecode, header.ps);
    append(desc.GS.pShaderBytecode, header.gs);
    if (cached)
      append(cached->GetBufferPointer(), header.cached);
    header.desc.pRootSignature = nullptr;
    header.desc.VS = {};
    header.desc.PS = {};
    header.desc.GS = {};
    header.desc.HS = {};
    header.desc.DS = {};
    header.desc.InputLayout = {};
    header.desc.StreamOutput = {};
    header.desc.CachedPSO = {};
    header.checksum = Hash(entry.bytes.data() + sizeof(header), total) ^
                      Hash(&header, sizeof(header));
    std::memcpy(entry.bytes.data(), &header, sizeof(header));
    {
      std::lock_guard lock(mutex);
      pending.push_back(std::move(entry));
    }
    ready.notify_one();
  }
  std::vector<std::pair<uint64_t, Microsoft::WRL::ComPtr<ID3D12PipelineState>>>
  Warm(ID3D12Device *device, ID3D12RootSignature *root) {
    std::vector<std::filesystem::path> files;
    size_t bytes = 0;
    for (auto &entry : std::filesystem::directory_iterator(folder))
      if (entry.is_regular_file() && entry.path().extension() == ".pso") {
        const auto size = entry.file_size();
        if (size >= sizeof(Header) && size <= sizeof(Header) + MaxEntry &&
            bytes + size <= 256 * 1024 * 1024) {
          files.push_back(entry.path());
          bytes += size;
        }
        if (files.size() >= 4096)
          break;
      }
    std::vector<
        std::pair<uint64_t, Microsoft::WRL::ComPtr<ID3D12PipelineState>>>
        results(files.size());
    std::atomic<size_t> next{0};
    auto load = [&] {
      for (;;) {
        const auto index = next.fetch_add(1);
        if (index >= files.size())
          return;
        std::ifstream file(files[index], std::ios::binary | std::ios::ate);
        if (!file)
          continue;
        const auto size = size_t(file.tellg());
        if (size < sizeof(Header) || size > sizeof(Header) + MaxEntry)
          continue;
        std::vector<uint8_t> data(size);
        file.seekg(0);
        file.read(reinterpret_cast<char *>(data.data()), size);
        Header h;
        std::memcpy(&h, data.data(), sizeof(h));
        const auto expected = h.checksum;
        h.checksum = 0;
        if (h.magic != Header{}.magic || h.version != 1 ||
            h.descriptor_size != sizeof(h.desc) ||
            size != sizeof(h) + size_t(h.vs) + h.ps + h.gs + h.cached ||
            expected != (Hash(data.data() + sizeof(h), size - sizeof(h)) ^
                         Hash(&h, sizeof(h))))
          continue;
        auto &p = h.desc;
        p.HS = {};
        p.DS = {};
        p.InputLayout = {};
        p.StreamOutput = {};
        p.NodeMask = 0;
        p.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
        p.pRootSignature = root;
        size_t at = sizeof(h);
        p.VS = {data.data() + at, h.vs};
        at += h.vs;
        p.PS = {h.ps ? data.data() + at : nullptr, h.ps};
        at += h.ps;
        p.GS = {h.gs ? data.data() + at : nullptr, h.gs};
        at += h.gs;
        p.CachedPSO = {h.cached ? data.data() + at : nullptr, h.cached};
        if (SUCCEEDED(device->CreateGraphicsPipelineState(
                &p, IID_PPV_ARGS(&results[index].second))))
          results[index].first = h.key;
      }
    };
    std::thread second(load);
    load();
    second.join();
    return results;
  }
};
