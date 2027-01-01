// SPDX-License-Identifier: GPL-3.0-only
// The numbers come from Windows, from the same counters that Task Manager reads. A thread of its
// own reads them twice a second, and only while the overlay shows, so that they cost the game
// nothing. The text is drawn without a window of ImGui, so that it takes no input.
#include "performance_overlay.h"

#include <rex/logging/log_category.h>
#include <rex/ui/ui_system.h>

#include <imgui.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h.
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "renderer/d3d12/bridge.h"

namespace ironman {
namespace {

using Clock = std::chrono::steady_clock;

struct Use {
  std::optional<double> cpu, cpu_game;              // Percent.
  std::optional<double> ram_game, ram, ram_all;     // Bytes.
  std::optional<double> gpu, gpu_game;              // Percent.
  std::optional<double> vram_game, vram, vram_all;  // Bytes.
};

uint64_t Ticks(const FILETIME& time) {
  return uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime;
}

// The counters of the graphics cards have an instance for each part of a card and each process,
// such as pid_1234_luid_0x00000000_0x0000C2F5_phys_0_eng_0_engtype_3D.
class GraphicsCounters {
 public:
  GraphicsCounters() {
    if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) {
      query_ = nullptr;
      return;
    }
    const auto add = [this](const wchar_t* path, PDH_HCOUNTER& counter) {
      if (PdhAddEnglishCounterW(query_, path, 0, &counter) != ERROR_SUCCESS) counter = nullptr;
    };
    add(L"\\GPU Engine(*)\\Utilization Percentage", engines_);
    add(L"\\GPU Process Memory(*)\\Dedicated Usage", process_memory_);
    add(L"\\GPU Adapter Memory(*)\\Dedicated Usage", card_memory_);
    own_ = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
  }
  ~GraphicsCounters() {
    if (query_) PdhCloseQuery(query_);
  }
  GraphicsCounters(const GraphicsCounters&) = delete;
  GraphicsCounters& operator=(const GraphicsCounters&) = delete;

  // The use of an engine is known from the second time on.
  void Read(Use& use) {
    if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return;
    // The card that the game is on, which is the one that holds most of its memory.
    std::map<std::wstring, double> own_memory;
    ForEach(process_memory_, [&](std::wstring_view name, double value) {
      if (name.starts_with(own_)) own_memory[CardOf(name)] += value;
    });
    const auto most = std::ranges::max_element(
        own_memory, {}, [](const auto& entry) { return entry.second; });
    if (most == own_memory.end() || most->first.empty()) return;
    const std::wstring& card = most->first;
    use.vram_game = most->second;
    double all = 0;
    ForEach(card_memory_, [&](std::wstring_view name, double value) {
      if (CardOf(name) == card) all += value;
    });
    if (all > 0) use.vram = all;
    use.vram_all = SizeOf(card);
    // Each engine can be busy for all of the time, so the busiest one says how busy the card is.
    std::map<std::wstring, std::pair<double, double>> engines;
    ForEach(engines_, [&](std::wstring_view name, double value) {
      if (CardOf(name) != card) return;
      auto& engine = engines[std::wstring(name.substr(name.find(L"luid_")))];
      engine.first += value;
      if (name.starts_with(own_)) engine.second += value;
    });
    if (engines.empty()) return;
    double busy = 0, busy_game = 0;
    for (const auto& [name, engine] : engines) {
      busy = std::max(busy, engine.first);
      busy_game = std::max(busy_game, engine.second);
    }
    use.gpu = std::min(busy, 100.0);
    use.gpu_game = std::min(busy_game, 100.0);
  }

 private:
  static std::wstring CardOf(std::wstring_view name) {
    const size_t start = name.find(L"luid_"), end = name.find(L"_phys_");
    if (start == name.npos || end == name.npos || end <= start) return {};
    return std::wstring(name.substr(start, end - start));
  }
  template <class F>
  void ForEach(PDH_HCOUNTER counter, F&& use) {
    if (!counter) return;
    DWORD bytes = 0, count = 0;
    constexpr DWORD kFormat = PDH_FMT_DOUBLE | PDH_FMT_NOCAP100;
    PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, kFormat, &bytes, &count, nullptr);
    // Processes come and go between the two calls.
    for (int i = 0; i < 3 && status == PDH_STATUS(PDH_MORE_DATA); ++i) {
      items_.resize(bytes / sizeof(items_[0]) + 1);
      bytes = DWORD(items_.size() * sizeof(items_[0]));
      status = PdhGetFormattedCounterArrayW(counter, kFormat, &bytes, &count, items_.data());
    }
    if (status != ERROR_SUCCESS || items_.empty()) return;
    for (DWORD i = 0; i < count; ++i) {
      const auto& item = items_[i];
      if (item.szName && (item.FmtValue.CStatus == PDH_CSTATUS_VALID_DATA ||
                          item.FmtValue.CStatus == PDH_CSTATUS_NEW_DATA))
        use(std::wstring_view(item.szName), item.FmtValue.doubleValue);
    }
  }
  std::optional<double> SizeOf(const std::wstring& card) {
    if (card == sized_) return size_;
    sized_ = card;
    size_.reset();
    const size_t first = card.find(L"0x"), second = card.find(L"0x", first + 2);
    if (first == card.npos || second == card.npos) return size_;
    const auto high = std::wcstoul(card.c_str() + first, nullptr, 16);
    const auto low = std::wcstoul(card.c_str() + second, nullptr, 16);
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return size_;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !size_ && SUCCEEDED(factory->EnumAdapters1(i, &adapter)); ++i) {
      DXGI_ADAPTER_DESC1 desc{};
      if (SUCCEEDED(adapter->GetDesc1(&desc)) && desc.AdapterLuid.LowPart == low &&
          DWORD(desc.AdapterLuid.HighPart) == high)
        size_ = double(desc.DedicatedVideoMemory);
      adapter->Release();
    }
    factory->Release();
    return size_;
  }

  PDH_HQUERY query_ = nullptr;
  PDH_HCOUNTER engines_ = nullptr, process_memory_ = nullptr, card_memory_ = nullptr;
  std::wstring own_, sized_;
  std::optional<double> size_;
  std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> items_;
};

class ProcessorCounters {
 public:
  void Read(Use& use) {
    FILETIME idle, kernel, user, made, ended, own_kernel, own_user;
    if (!GetSystemTimes(&idle, &kernel, &user) ||
        !GetProcessTimes(GetCurrentProcess(), &made, &ended, &own_kernel, &own_user))
      return;
    // The time of the kernel has the idle time in it. All are sums over all cores.
    const uint64_t whole = Ticks(kernel) + Ticks(user), rest = Ticks(idle),
                   own = Ticks(own_kernel) + Ticks(own_user);
    if (whole_ && whole > whole_) {
      const double passed = double(whole - whole_);
      use.cpu = std::clamp(100 * (1 - double(rest - rest_) / passed), 0.0, 100.0);
      use.cpu_game = std::clamp(100 * double(own - own_) / passed, 0.0, 100.0);
    }
    whole_ = whole;
    rest_ = rest;
    own_ = own;
  }

 private:
  uint64_t whole_ = 0, rest_ = 0, own_ = 0;
};

void ReadMemory(Use& use) {
  PROCESS_MEMORY_COUNTERS own{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &own, sizeof(own)))
    use.ram_game = double(own.WorkingSetSize);
  MEMORYSTATUSEX all{};
  all.dwLength = sizeof(all);
  if (GlobalMemoryStatusEx(&all)) {
    use.ram = double(all.ullTotalPhys - all.ullAvailPhys);
    use.ram_all = double(all.ullTotalPhys);
  }
}

class PerformanceOverlay final : public rex::ui::DialogBase {
 public:
  PerformanceOverlay() : reader_([this](std::stop_token stop) { Read(stop); }) {}

  void OnShow() override {
    frames_ = IronManFramesEnded();
    since_ = last_ = Clock::now();
    last_frames_ = frames_;
    worst_ = 0;
    rate_.reset();
    std::lock_guard lock(mutex_);
    use_ = {};
  }

  bool Draw(ImGuiIO& io) override {
    bool asleep;
    {
      std::lock_guard lock(mutex_);
      const auto now = Clock::now();
      asleep = now - drawn_ >= kAwake;
      drawn_ = now;
    }
    if (asleep) wake_.notify_one();
    CountFrames();
    std::vector<std::string> lines;
    Write(lines);
    if (io.DisplaySize.x <= 0 || io.DisplaySize.y <= 0) return true;

    if (!font_) font_ = FindFont(io);
    // As large at all resolutions, but on a narrow window all of a line has to fit.
    float size = io.DisplaySize.y * 0.026f, widest = 0;
    const auto width_of = [&](const std::string& line) {
      return font_->CalcTextSizeA(size, 1e9f, 0, line.c_str()).x;
    };
    for (const auto& line : lines) widest = std::max(widest, width_of(line));
    if (const float room = io.DisplaySize.x * 0.9f; widest > room) {
      size *= room / widest;
      widest = room;
    }
    const float step = size * 1.3f, edge = size * 0.6f;
    const ImVec2 corner{io.DisplaySize.y * 0.03f, io.DisplaySize.y * 0.03f};
    ImDrawList& list = *ImGui::GetForegroundDrawList();
    list.AddRectFilled(corner,
                       {corner.x + widest + edge * 2, corner.y + step * float(lines.size()) + edge},
                       IM_COL32(8, 9, 14, 150));
    float y = corner.y + edge * 0.5f + (step - size) / 2;
    for (const auto& line : lines) {
      list.AddText(font_, size, {corner.x + edge, y}, IM_COL32_WHITE, line.c_str());
      y += step;
    }
    return true;
  }

 private:
  static ImFont* FindFont(ImGuiIO& io) {
    wchar_t windows[MAX_PATH]{};
    if (GetWindowsDirectoryW(windows, MAX_PATH)) {
      const auto path = std::filesystem::path(windows) / L"Fonts" / L"consolab.ttf";
      std::error_code error;
      if (std::filesystem::exists(path, error)) {
        ImFontConfig config;
        config.Flags |= ImFontFlags_NoLoadError;
        if (ImFont* font = io.Fonts->AddFontFromFileTTF(path.string().c_str(), 24, &config))
          return font;
      }
    }
    return ImGui::GetFont();
  }

  // The overlay is drawn once for each picture that is shown.
  void CountFrames() {
    const auto now = Clock::now();
    const uint64_t frames = IronManFramesEnded();
    if (frames > last_frames_) {
      worst_ = std::max(worst_, std::chrono::duration<double, std::milli>(now - last_).count() /
                                    double(frames - last_frames_));
      last_ = now;
      last_frames_ = frames;
    }
    const double passed = std::chrono::duration<double>(now - since_).count();
    if (passed < 0.5 || frames <= frames_) return;
    rate_ = {double(frames - frames_) / passed, worst_};
    since_ = now;
    frames_ = frames;
    worst_ = 0;
  }

  void Write(std::vector<std::string>& lines) {
    Use use;
    {
      std::lock_guard lock(mutex_);
      use = use_;
    }
    const auto percent = [](const std::optional<double>& value) {
      char text[16] = "-";
      if (value) std::snprintf(text, sizeof(text), "%.0f%%", *value);
      return std::string(text);
    };
    const auto size = [](const std::optional<double>& value) {
      char text[16] = "-";
      if (value) std::snprintf(text, sizeof(text), "%.1f", *value / 1073741824);
      return std::string(text);
    };
    char text[96] = "FPS   -";
    if (rate_)
      std::snprintf(text, sizeof(text), "FPS   %.1f   %.2f ms  (worst %.1f)", rate_->first,
                    1000 / rate_->first, rate_->second);
    lines.emplace_back(text);
    IronManVideoStatus status;
    IronManGetVideoStatus(&status);
    if (status.scene_width != status.render_width || status.scene_height != status.render_height)
      std::snprintf(text, sizeof(text), "RES   %ux%u  to %ux%u", status.scene_width,
                    status.scene_height, status.render_width, status.render_height);
    else
      std::snprintf(text, sizeof(text), "RES   %ux%u", status.render_width, status.render_height);
    lines.emplace_back(text);
    lines.push_back("CPU   " + percent(use.cpu) + "  (game " + percent(use.cpu_game) + ")");
    lines.push_back("RAM   " + size(use.ram_game) + " GB  (PC " + size(use.ram) + " / " +
                    size(use.ram_all) + " GB)");
    lines.push_back("GPU   " + percent(use.gpu) + "  (game " + percent(use.gpu_game) +
                    ")  D3D12");
    lines.push_back("VRAM  " + size(use.vram) + " / " + size(use.vram_all) + " GB  (game " +
                    size(use.vram_game) + " GB)");
  }

  void Read(std::stop_token stop) {
    using namespace std::chrono_literals;
    std::optional<GraphicsCounters> graphics;
    ProcessorCounters processor;
    std::unique_lock lock(mutex_);
    const auto showing = [this] { return Clock::now() - drawn_ < kAwake; };
    while (!stop.stop_requested()) {
      if (!wake_.wait(lock, stop, showing)) return;
      lock.unlock();
      if (!graphics) graphics.emplace();
      Use use;
      processor.Read(use);
      ReadMemory(use);
      graphics->Read(use);
      lock.lock();
      use_ = use;
      // Until the next time, or until the game ends.
      wake_.wait_for(lock, stop, 500ms, [] { return false; });
    }
  }

  static constexpr auto kAwake = std::chrono::seconds(1);  // For how long after it was drawn.

  std::mutex mutex_;
  std::condition_variable_any wake_;
  Use use_;
  Clock::time_point drawn_{};
  ImFont* font_ = nullptr;
  uint64_t frames_ = 0, last_frames_ = 0;
  Clock::time_point since_{}, last_{};
  double worst_ = 0;
  std::optional<std::pair<double, double>> rate_;  // In a second, and the longest in ms.
  std::jthread reader_;                            // Last, as it uses all of the others.
};

std::unique_ptr<rex::ui::IDialog> Create(rex::ui::IUISystem&) {
  return std::make_unique<PerformanceOverlay>();
}

}  // namespace

void AddPerformanceOverlay(rex::ui::IUISystem& ui) {
  static constexpr rex::ui::OverlayConfig kOverlays[] = {
      {"performance", {rex::VirtualKey::kF1}, &Create},
  };
  if (auto added = ui.AddOverlays(kOverlays); !added)
    REXLOG_WARN("IronMan: no performance overlay, {}", added.error().message);
}

}  // namespace ironman
