#pragma once
#include <algorithm>
#include <future>
// Compile first-use pipelines while the PM4 thread prepares the rest of the
// frame. Draws retain a future; recording waits if compilation is unfinished,
// never drops a particle or substitutes a visually incorrect pipeline.
class NativePsoWorkers {
public:
  using Pipeline = Microsoft::WRL::ComPtr<ID3D12PipelineState>;
  using Future = std::shared_future<Pipeline>;

private:
  struct Task {
    uint64_t key;
    bool store;
    uint64_t name;  // In the cache on disk.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
    std::vector<uint8_t> vs, ps, gs;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
    std::promise<Pipeline> result;
  };
  std::mutex mutex;
  std::condition_variable ready;
  std::deque<std::unique_ptr<Task>> tasks;
  std::array<std::thread, 4> threads;
  bool stop = false;
  std::atomic<uint64_t> count{0}, loads{0}, nanoseconds{0}, failures{0},
      cache_failures{0};

public:
  ~NativePsoWorkers() { Finish(); }
  void Start(ID3D12Device *device, NativePipelineCache *cache) {
    stop = false;
    for (auto &thread : threads)
      thread = std::thread([this, device, cache] {
        for (;;) {
          std::unique_ptr<Task> task;
          {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return stop || !tasks.empty(); });
            if (tasks.empty())
              return;
            task = std::move(tasks.front());
            tasks.pop_front();
          }
          try {
            auto &p = task->desc;
            p.VS = {task->vs.data(), task->vs.size()};
            p.PS = {task->ps.empty() ? nullptr : task->ps.data(),
                    task->ps.size()};
            p.GS = {task->gs.empty() ? nullptr : task->gs.data(),
                    task->gs.size()};
            p.pRootSignature = task->root.Get();
            Pipeline result;
            const auto begin = std::chrono::steady_clock::now();
            std::vector<uint8_t> blob;
            HRESULT hr = E_FAIL;
            if (task->store && cache->Has(task->name) &&
                !(blob = cache->Load(task->name)).empty()) {
              p.CachedPSO = {blob.data(), blob.size()};
              hr = device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&result));
              p.CachedPSO = {};
            }
            const bool loaded = SUCCEEDED(hr);
            if (!loaded)
              hr = device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&result));
            nanoseconds += std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now() - begin)
                               .count();
            if (FAILED(hr)) {
              std::fprintf(stderr, "NATIVE_PSO_FAILED async key=%llx hr=%08x\n",
                           task->key, uint32_t(hr));
              throw std::runtime_error("Background native PSO creation failed");
            }
            ++(loaded ? loads : count);
            // Recording needs the PSO, not its serialized cache blob. Publish
            // before optional driver blob extraction and disk-cache enqueue.
            task->result.set_value(result);
            try {
              if (task->store && !loaded)
                cache->Store(task->name, result.Get());
            } catch (...) {
              ++cache_failures;
              std::fprintf(stderr, "NATIVE_PSO_CACHE_WRITE_FAILED key=%llx\n",
                           task->key);
            }
          } catch (...) {
            ++failures;
            task->result.set_exception(std::current_exception());
          }
        }
      });
  }
  // The cache on disk has no place for stream output, so those are not stored. What they
  // point at has to last.
  Future Enqueue(uint64_t key, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &p,
                 bool store = true, uint64_t name = 0) {
    auto task = std::make_unique<Task>();
    task->key = key;
    task->store = store;
    task->name = name;
    task->desc = p;
    task->root = p.pRootSignature;
    auto copy = [](std::vector<uint8_t> &to, D3D12_SHADER_BYTECODE from) {
      if (from.BytecodeLength) {
        auto bytes = static_cast<const uint8_t *>(from.pShaderBytecode);
        to.assign(bytes, bytes + from.BytecodeLength);
      }
    };
    copy(task->vs, p.VS);
    copy(task->ps, p.PS);
    copy(task->gs, p.GS);
    auto future = task->result.get_future().share();
    {
      std::lock_guard lock(mutex);
      // A draw waits for its own. Those for the passes of the renderer are left out until then.
      if (store)
        tasks.insert(std::ranges::find(tasks, false, [](const auto &other) { return other->store; }),
                     std::move(task));
      else
        tasks.push_back(std::move(task));
    }
    ready.notify_one();
    return future;
  }
  void Finish() {
    {
      std::lock_guard lock(mutex);
      stop = true;
    }
    ready.notify_all();
    for (auto &thread : threads)
      if (thread.joinable())
        thread.join();
  }
  void Report(const std::filesystem::path &path) {
    std::ofstream out(path / "pso-workers.json");
    out << "{\"workers\":4,\"created\":" << count.load()
        << ",\"loaded\":" << loads.load() << ",\"compile_ms\":" << nanoseconds.load() * 1e-6
        << ",\"failures\":" << failures.load()
        << ",\"cache_failures\":" << cache_failures.load()
        << ",\"first_use_may_wait\":true}";
  }
};
