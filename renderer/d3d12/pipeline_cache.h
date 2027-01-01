#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

// Pipelines on disk. A pipeline has a name that says all about it but how its shaders were
// translated. Two things are kept under that name:
//
// What the driver of the graphics card made of it, in a folder for this translation and this
// driver. It is read when something is first drawn with it, so none takes memory before that.
//
// What it is, and the shaders of the title that are in it, in the folder `known`. That stays when
// the translation or the driver changes, and everything in it is made again before the title
// starts, see PrepareShaders. This has parts of the title, so it is only for this computer.
struct NativePipelineRecord {
  uint64_t magic = 0x3143455250494d49ull, name = 0, vs_key = 0, ps_key = 0;
  uint32_t geometry = 0, descriptor_size = sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC);
  D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};  // Without what it points at.
  uint64_t checksum = 0;
};

// What a pipeline does not use gets the same value each time, so that it has one name.
inline void CanonicalPipeline(D3D12_GRAPHICS_PIPELINE_STATE_DESC &p) {
  for (unsigned i = 0; i < 8; ++i) {
    auto &b = p.BlendState.RenderTarget[i];
    if (b.BlendEnable && i < p.NumRenderTargets)
      continue;
    b.BlendEnable = b.LogicOpEnable = FALSE;
    b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE;
    b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO;
    b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.LogicOp = D3D12_LOGIC_OP_NOOP;
    if (i >= p.NumRenderTargets)
      b.RenderTargetWriteMask = 0;
  }
  auto &d = p.DepthStencilState;
  if (!d.DepthEnable) {
    d.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
  }
  if (!d.StencilEnable) {
    d.StencilReadMask = d.StencilWriteMask = 255;
    d.FrontFace = d.BackFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
  }
}
inline uint64_t NamePipeline(const D3D12_GRAPHICS_PIPELINE_STATE_DESC &p, uint64_t vs_key,
                             uint64_t ps_key, uint32_t geometry) {
  std::vector<uint64_t> v{2, vs_key, ps_key, geometry, uint64_t(p.PrimitiveTopologyType),
                          p.NumRenderTargets, uint64_t(p.DSVFormat), p.SampleDesc.Count,
                          p.SampleMask, uint64_t(p.BlendState.IndependentBlendEnable),
                          uint64_t(p.BlendState.AlphaToCoverageEnable)};
  for (unsigned i = 0; i < p.NumRenderTargets && i < 8; ++i) {
    const auto &b = p.BlendState.RenderTarget[i];
    v.insert(v.end(), {uint64_t(p.RTVFormats[i]), uint64_t(b.BlendEnable), uint64_t(b.SrcBlend),
                       uint64_t(b.DestBlend), uint64_t(b.BlendOp), uint64_t(b.SrcBlendAlpha),
                       uint64_t(b.DestBlendAlpha), uint64_t(b.BlendOpAlpha),
                       uint64_t(b.RenderTargetWriteMask)});
  }
  const auto &r = p.RasterizerState;
  v.insert(v.end(), {uint64_t(r.FillMode), uint64_t(r.CullMode), uint64_t(r.FrontCounterClockwise),
                     uint64_t(r.DepthClipEnable)});
  const auto &d = p.DepthStencilState;
  v.insert(v.end(), {uint64_t(d.DepthEnable), uint64_t(d.DepthWriteMask), uint64_t(d.DepthFunc),
                     uint64_t(d.StencilEnable), d.StencilReadMask, d.StencilWriteMask});
  for (const auto *face : {&d.FrontFace, &d.BackFace})
    v.insert(v.end(), {uint64_t(face->StencilFailOp), uint64_t(face->StencilDepthFailOp),
                       uint64_t(face->StencilPassOp), uint64_t(face->StencilFunc)});
  return rex::HashXXH3(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(v.data()),
                                                v.size() * sizeof(uint64_t)));
}

class NativePipelineCache {
  static uint64_t Hash(const void *data, size_t size) {
    return rex::HashXXH3(
        std::span<const uint8_t>(static_cast<const uint8_t *>(data), size));
  }
  struct Header {
    uint64_t magic = 0x3242424f5350494dull, name = 0, checksum = 0;
  };
  struct Write {
    std::filesystem::path path;
    std::vector<uint8_t> bytes;
  };
  std::filesystem::path folder, known;
  std::mutex mutex;
  std::condition_variable ready, written;
  std::vector<Write> pending;
  std::unordered_set<uint64_t> stored, recorded;
  std::thread writer;
  bool stop = false, writing = false;
  static constexpr size_t MaxEntry = 16 * 1024 * 1024;

  static std::vector<uint8_t> ReadAll(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    std::vector<uint8_t> bytes;
    if (!file)
      return bytes;
    const auto size = file.tellg();
    if (size <= 0 || size_t(size) > MaxEntry)
      return bytes;
    bytes.resize(size_t(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(bytes.data()), size))
      bytes.clear();
    return bytes;
  }
  static void List(const std::filesystem::path &from, const char *extension,
                   std::unordered_set<uint64_t> &names) {
    std::error_code error;
    for (std::filesystem::directory_iterator entry(from, error), end; !error && entry != end;
         entry.increment(error))
      if (entry->path().extension() == extension)
        names.insert(std::strtoull(entry->path().stem().string().c_str(), nullptr, 10));
  }
  void Push(std::filesystem::path path, std::vector<uint8_t> bytes) {
    {
      std::lock_guard lock(mutex);
      pending.push_back({std::move(path), std::move(bytes)});
    }
    ready.notify_one();
  }

public:
  ~NativePipelineCache() { Finish(); }
  // `root` is the folder for all translations and drivers.
  void Open(const std::filesystem::path &root, const std::filesystem::path &path) {
    stop = false;
    folder = path;
    known = root / "known";
    std::filesystem::create_directories(folder);
    std::filesystem::create_directories(known);
    List(folder, ".blob", stored);
    List(known, ".pipeline", recorded);
    writer = std::thread([this] {
      for (;;) {
        std::vector<Write> batch;
        {
          std::unique_lock lock(mutex);
          writing = false;
          written.notify_all();
          ready.wait(lock, [&] { return stop || !pending.empty(); });
          batch.swap(pending);
          if (batch.empty() && stop)
            return;
          writing = true;
        }
        for (auto &entry : batch) {
          // Half a file would be worse than none.
          auto half = entry.path;
          half += ".new";
          {
            std::ofstream file(half, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char *>(entry.bytes.data()),
                       std::streamsize(entry.bytes.size()));
            if (!file.flush())
              continue;
          }
          std::error_code error;
          std::filesystem::rename(half, entry.path, error);
        }
      }
    });
  }
  // All that was stored is on disk after this.
  void Flush() {
    std::unique_lock lock(mutex);
    if (writer.joinable())
      written.wait(lock, [&] { return pending.empty() && !writing; });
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
  bool Has(uint64_t name) {
    std::lock_guard lock(mutex);
    return stored.contains(name);
  }
  size_t Count() {
    std::lock_guard lock(mutex);
    return stored.size();
  }
  void Store(uint64_t name, ID3D12PipelineState *pipeline) {
    if (folder.empty())
      return;
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (FAILED(pipeline->GetCachedBlob(&blob)) || !blob || !blob->GetBufferSize() ||
        blob->GetBufferSize() > MaxEntry - sizeof(Header))
      return;
    std::vector<uint8_t> bytes(sizeof(Header) + blob->GetBufferSize());
    std::memcpy(bytes.data() + sizeof(Header), blob->GetBufferPointer(), blob->GetBufferSize());
    Header header;
    header.name = name;
    header.checksum = Hash(blob->GetBufferPointer(), blob->GetBufferSize());
    std::memcpy(bytes.data(), &header, sizeof(header));
    {
      std::lock_guard lock(mutex);
      stored.insert(name);
    }
    Push(folder / (std::to_string(name) + ".blob"), std::move(bytes));
  }
  // Empty if there is none or it is damaged.
  std::vector<uint8_t> Load(uint64_t name) {
    auto bytes = ReadAll(folder / (std::to_string(name) + ".blob"));
    Header header;
    if (bytes.size() <= sizeof(header))
      return {};
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.magic != Header{}.magic || header.name != name ||
        header.checksum != Hash(bytes.data() + sizeof(header), bytes.size() - sizeof(header)))
      return {};
    bytes.erase(bytes.begin(), bytes.begin() + sizeof(header));
    return bytes;
  }
  // Remembers a pipeline that the title draws with.
  void Record(uint64_t name, uint64_t vs_key, uint64_t ps_key, uint32_t geometry,
              const D3D12_GRAPHICS_PIPELINE_STATE_DESC &desc) {
    {
      std::lock_guard lock(mutex);
      if (known.empty() || !recorded.insert(name).second)
        return;
    }
    NativePipelineRecord record;
    record.name = name;
    record.vs_key = vs_key;
    record.ps_key = ps_key;
    record.geometry = geometry;
    record.desc = desc;
    record.desc.pRootSignature = nullptr;
    record.desc.VS = record.desc.PS = record.desc.GS = record.desc.HS = record.desc.DS = {};
    record.desc.InputLayout = {};
    record.desc.StreamOutput = {};
    record.desc.CachedPSO = {};
    record.checksum = Hash(&record, offsetof(NativePipelineRecord, checksum));
    std::vector<uint8_t> bytes(sizeof(record));
    std::memcpy(bytes.data(), &record, sizeof(record));
    Push(known / (std::to_string(name) + ".pipeline"), std::move(bytes));
  }
  // Those that the title drew with before and that are not stored for this translation.
  std::vector<NativePipelineRecord> Missing() {
    std::vector<uint64_t> names;
    {
      std::lock_guard lock(mutex);
      for (const uint64_t name : recorded)
        if (!stored.contains(name))
          names.push_back(name);
    }
    std::vector<NativePipelineRecord> records;
    for (const uint64_t name : names) {
      const auto bytes = ReadAll(known / (std::to_string(name) + ".pipeline"));
      NativePipelineRecord record;
      if (bytes.size() != sizeof(record))
        continue;
      std::memcpy(&record, bytes.data(), sizeof(record));
      if (record.magic == NativePipelineRecord{}.magic && record.name == name &&
          record.descriptor_size == sizeof(record.desc) &&
          record.checksum == Hash(&record, offsetof(NativePipelineRecord, checksum)) &&
          record.name == NamePipeline(record.desc, record.vs_key, record.ps_key, record.geometry))
        records.push_back(record);
    }
    return records;
  }
  bool Marked(uint64_t key) {
    std::error_code error;
    return std::filesystem::exists(folder / (std::to_string(key) + ".prepared"), error);
  }
  void Mark(uint64_t key) { Push(folder / (std::to_string(key) + ".prepared"), {1}); }
  // A shader of the title, by the key that the pipelines have.
  void KeepShader(uint64_t key, const uint8_t *data, size_t size) {
    if (known.empty())
      return;
    const auto path = known / (std::to_string(key) + ".shader");
    std::error_code error;
    if (std::filesystem::exists(path, error))
      return;
    std::vector<uint8_t> bytes(size + sizeof(uint64_t));
    const uint64_t checksum = Hash(data, size);
    std::memcpy(bytes.data(), &checksum, sizeof(checksum));
    std::memcpy(bytes.data() + sizeof(checksum), data, size);
    Push(path, std::move(bytes));
  }
  std::vector<uint8_t> KeptShader(uint64_t key) {
    auto bytes = ReadAll(known / (std::to_string(key) + ".shader"));
    uint64_t checksum;
    if (bytes.size() <= sizeof(checksum))
      return {};
    std::memcpy(&checksum, bytes.data(), sizeof(checksum));
    bytes.erase(bytes.begin(), bytes.begin() + sizeof(checksum));
    if (checksum != Hash(bytes.data(), bytes.size()))
      return {};
    return bytes;
  }
};
