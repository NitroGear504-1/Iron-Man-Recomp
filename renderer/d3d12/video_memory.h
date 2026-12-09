// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
// DXGI process accounting, sampled independently of slow guest frames.
// CurrentUsage/Budget is not a per-resource residency proof.
class VideoMemoryTrace {
  Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
  std::ofstream log;
  std::jthread sampler;
  std::chrono::steady_clock::time_point start;
  void Sample() {
    DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
    const HRESULT a = adapter->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    const HRESULT b = adapter->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
    log << std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         start)
               .count()
        << ',' << local.CurrentUsage << ',' << local.Budget << ','
        << local.CurrentReservation << ',' << shared.CurrentUsage << ','
        << shared.Budget << ',' << uint32_t(a) << ',' << uint32_t(b) << '\n';
  }

public:
  void Start(IDXGIAdapter1 *source, const std::filesystem::path &output) {
    if (FAILED(source->QueryInterface(IID_PPV_ARGS(&adapter))))
      throw std::runtime_error("DXGI process memory accounting unavailable");
    start = std::chrono::steady_clock::now();
    log.open(output / "process-memory.csv");
    log << "seconds,local_usage_bytes,local_budget_bytes,local_reserved_bytes,"
           "nonlocal_usage_bytes,nonlocal_budget_bytes,local_hr,nonlocal_hr\n";
    sampler = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        Sample();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      Sample();
      log.flush();
    });
  }
  void Stop() {
    if (sampler.joinable()) {
      sampler.request_stop();
      sampler.join();
    }
    log.close();
    adapter.Reset();
  }
  ~VideoMemoryTrace() { Stop(); }
};
