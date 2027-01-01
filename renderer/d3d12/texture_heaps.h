#pragma once
// Non-overlapping, monotonic placed-texture allocations. Each texture retains
// its heap; existing fence-retained CachedResource lifetimes also retain it.
// Ranges are never aliased/reused. Entire heaps retire with their last texture.
class NativeTextureHeaps {
public:
  struct Stats {
    std::atomic<uint64_t> created{0}, live{0}, live_bytes{0}, peak_bytes{0},
        placed{0}, fallbacks{0};
  };
  struct Block {
    std::shared_ptr<Stats> stats;
    Microsoft::WRL::ComPtr<ID3D12Heap> heap;
    uint64_t size = 0, cursor = 0;
    ~Block() {
      heap.Reset();
      if (size) {
        --stats->live;
        stats->live_bytes -= size;
      }
    }
  };

private:
  class Lifetime final : public IUnknown {
    std::atomic<ULONG> refs{1};
    std::shared_ptr<Block> block;

  public:
    explicit Lifetime(std::shared_ptr<Block> owner) : block(std::move(owner)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
      if (!out)
        return E_POINTER;
      *out = nullptr;
      if (!IsEqualIID(iid, IID_IUnknown))
        return E_NOINTERFACE;
      *out = static_cast<IUnknown *>(this);
      AddRef();
      return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
      const ULONG left = --refs;
      if (!left)
        delete this;
      return left;
    }
  };
  inline static constexpr GUID LifetimeKey{
      0x12cc9f4b,
      0x63e4,
      0x4718,
      {0xa3, 0x0e, 0x39, 0xf5, 0x5a, 0x2d, 0xb6, 0x81}};
  std::shared_ptr<Stats> stats = std::make_shared<Stats>();
  std::shared_ptr<Block> current;
  // Empty ones that another thread has made ahead.
  std::mutex spare_mutex;
  std::vector<std::shared_ptr<Block>> spare;
  size_t making = 0;
  static constexpr uint64_t BlockSize = uint64_t(8) * 1024 * 1024;
  D3D12_HEAP_TYPE type;
  static uint64_t Align(uint64_t n, uint64_t alignment) {
    return (n + alignment - 1) & ~(alignment - 1);
  }

  // On any thread.
  HRESULT MakeBlock(ID3D12Device *device, uint64_t size, uint64_t alignment,
                    std::shared_ptr<Block> &result) {
    auto block = std::make_shared<Block>();
    block->stats = stats;
    D3D12_HEAP_DESC heap{};
    heap.SizeInBytes = Align(std::max(BlockSize, size), alignment);
    heap.Alignment = std::max(
        uint64_t(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT), alignment);
    heap.Properties.Type = type;
    heap.Properties.CreationNodeMask = heap.Properties.VisibleNodeMask = 1;
    heap.Flags = type == D3D12_HEAP_TYPE_UPLOAD
                     ? D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS
                     : D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
    const auto made = device->CreateHeap(&heap, IID_PPV_ARGS(&block->heap));
    if (FAILED(made))
      return made;
    block->size = heap.SizeInBytes;
    ++stats->created;
    ++stats->live;
    const uint64_t live =
        stats->live_bytes.fetch_add(block->size) + block->size;
    auto peak = stats->peak_bytes.load();
    while (peak < live &&
           !stats->peak_bytes.compare_exchange_weak(peak, live)) {
    }
    result = std::move(block);
    return S_OK;
  }

public:
  // Sees to it that there are `count` spare blocks, made by `helpers`.
  void Stock(ID3D12Device *device, size_t count, ironman::d3d12::Helpers &helpers) {
    std::vector<std::shared_ptr<Block>> rest;
    std::lock_guard lock(spare_mutex);
    while (spare.size() > count) {
      rest.push_back(std::move(spare.back()));
      spare.pop_back();
    }
    if (!rest.empty())
      helpers.Ahead([rest = std::move(rest)]() mutable { rest.clear(); });
    while (spare.size() + making < count) {
      ++making;
      helpers.Ahead([this, device] {
        std::shared_ptr<Block> block;
        const bool made =
            SUCCEEDED(MakeBlock(device, BlockSize, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT, block));
        std::lock_guard lock(spare_mutex);
        --making;
        if (made)
          spare.push_back(std::move(block));
      });
    }
  }
  explicit NativeTextureHeaps(
      D3D12_HEAP_TYPE heap_type = D3D12_HEAP_TYPE_DEFAULT)
      : type(heap_type) {}
  HRESULT Create(ID3D12Device *device, const D3D12_RESOURCE_DESC &desc,
                 Microsoft::WRL::ComPtr<ID3D12Resource> &resource,
                 std::shared_ptr<Block> &lease) {
    const auto info = device->GetResourceAllocationInfo(0, 1, &desc);
    if (!info.Alignment || info.SizeInBytes == UINT64_MAX)
      return E_INVALIDARG;
    uint64_t offset = current ? Align(current->cursor, info.Alignment) : 0;
    if (!current || offset + info.SizeInBytes > current->size) {
      std::shared_ptr<Block> block;
      if (info.SizeInBytes <= BlockSize &&
          info.Alignment <= D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) {
        std::lock_guard lock(spare_mutex);
        if (!spare.empty()) {
          block = std::move(spare.back());
          spare.pop_back();
        }
      }
      if (!block)
        if (const auto made = MakeBlock(device, info.SizeInBytes, info.Alignment, block);
            FAILED(made))
          return made;
      current = std::move(block);
      offset = 0;
    }
    auto result = device->CreatePlacedResource(
        current->heap.Get(), offset, &desc,
        type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ
                                       : D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr, IID_PPV_ARGS(&resource));
    if (SUCCEEDED(result)) {
      // Plain ComPtr upload-retirement queues also retain the heap, even
      // after the owning CachedResource leaves the texture cache.
      auto *owner = new Lifetime(current);
      result = resource->SetPrivateDataInterface(LifetimeKey, owner);
      owner->Release();
      if (FAILED(result))
        resource.Reset();
    }
    if (SUCCEEDED(result)) {
      current->cursor = offset + info.SizeInBytes;
      lease = current;
      ++stats->placed;
    }
    return result;
  }
  void Fallback() { ++stats->fallbacks; }
  void Finish(const std::filesystem::path &folder,
              const char *name = "texture-heaps.json") {
    current.reset();
    spare.clear();
    std::ofstream out(folder / name);
    out << "{\"blocks_created\":" << stats->created.load()
        << ",\"placed_resources\":" << stats->placed.load()
        << ",\"committed_fallbacks\":" << stats->fallbacks.load()
        << ",\"peak_heap_mib\":" << stats->peak_bytes.load() / 1048576.0
        << ",\"live_blocks_after_shutdown\":" << stats->live.load()
        << ",\"live_bytes_after_shutdown\":" << stats->live_bytes.load() << "}";
    if (stats->live.load())
      std::fprintf(stderr, "NATIVE_D3D12_ERROR placed texture heap still "
                           "referenced at shutdown\n");
  }
};
