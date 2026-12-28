// SPDX-FileCopyrightText: Copyright (C) 2026 NitroGear504
// SPDX-License-Identifier: GPL-3.0-only
#include "slow_frames.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>

#include "renderer/d3d12/bridge.h"
#include "runtime/frame_rate.h"

namespace ironman {
namespace {

using Clock = std::chrono::steady_clock;

// A hitch is one frame that takes much longer than those before it. While it lasts, this
// looks at where every thread is, which tells what the game waits for.
constexpr double kHitch = 2.2;        // Times the usual length of a frame.
constexpr double kHitchMore = 5;      // And this many ms longer.
constexpr double kLoading = 70;       // Longer than this is loading. Not written.
constexpr size_t kRounds = 6;         // Looks at all threads, one about every 2 ms.
constexpr size_t kThreads = 96;
constexpr size_t kStackWords = 512;   // Looked at for return addresses.
constexpr size_t kCallers = 16;
constexpr int kMostHitches = 60;

struct Module {
  const char* name;
  uintptr_t begin = 0, end = 0;
};

Module FindModule(const char* name, const char* shown) {
  Module out{shown};
  const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(name));
  if (!base) return out;
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  out.begin = base;
  out.end = base + nt->OptionalHeader.SizeOfImage;
  return out;
}

struct Thread {
  HANDLE handle = nullptr;
  DWORD id = 0;
};

struct Sample {
  uint32_t thread = 0, words = 0, round = 0;
  uintptr_t at = 0;
  std::array<uintptr_t, kStackWords> stack;
};

std::vector<Thread> OpenThreads() {
  std::vector<Thread> out;
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (all == INVALID_HANDLE_VALUE) return out;
  const DWORD process = GetCurrentProcessId(), self = GetCurrentThreadId();
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
    if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
    const HANDLE handle =
        OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                   entry.th32ThreadID);
    if (handle) out.push_back({handle, entry.th32ThreadID});
  }
  CloseHandle(all);
  return out;
}

// Between the stop and the start of the thread nothing here may need a lock,
// memory included, since the thread may hold it.
bool Take(const Thread& thread, Sample& out) {
  if (SuspendThread(thread.handle) == DWORD(-1)) return false;
  CONTEXT context;
  context.ContextFlags = CONTEXT_CONTROL;
  const bool ok = GetThreadContext(thread.handle, &context) != 0;
  if (ok) {
    out.at = context.Rip;
    MEMORY_BASIC_INFORMATION memory;
    if (VirtualQuery(reinterpret_cast<const void*>(context.Rsp), &memory, sizeof(memory)) &&
        memory.State == MEM_COMMIT && !(memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
      const uintptr_t end = reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize;
      out.words = uint32_t(std::min<size_t>(kStackWords, (end - context.Rsp) / 8));
      std::memcpy(out.stack.data(), reinterpret_cast<const void*>(context.Rsp), out.words * 8);
    }
  }
  ResumeThread(thread.handle);
  return ok;
}

using Samples = std::array<Sample, kRounds * kThreads>;

void CloseThreads(std::vector<Thread>& threads) {
  for (const auto& thread : threads) CloseHandle(thread.handle);
  threads.clear();
}

void WriteSample(std::ofstream& file, const Sample& sample) {
  static const std::array<Module, 6> modules = {
      FindModule(nullptr, "exe"), FindModule("ironman_native_backend.dll", "backend"),
      FindModule("rexgpu-xenos-null.dll", "gpu"), FindModule("rexkernel.dll", "kernel"),
      FindModule("rexbase.dll", "base"), FindModule("rexruntime.dll", "runtime")};
  const auto place = [&](uintptr_t address) {
    for (const auto& module : modules)
      if (address >= module.begin && address < module.end) return &module;
    return static_cast<const Module*>(nullptr);
  };
  file << std::dec << sample.round << ' ' << sample.thread << std::hex;
  if (const Module* module = place(sample.at)) {
    file << ' ' << module->name << '+' << sample.at - module->begin;
  } else {
    // Another library: its name is looked up now that every thread runs.
    HMODULE other = nullptr;
    char path[MAX_PATH] = "";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(sample.at), &other) &&
        GetModuleFileNameA(other, path, MAX_PATH)) {
      const char* name = std::strrchr(path, '\\');
      file << ' ' << (name ? name + 1 : path) << '+'
           << sample.at - reinterpret_cast<uintptr_t>(other);
    } else {
      file << " other+" << sample.at;
    }
  }
  // Everything on the stack that points into the game: its callers, and some
  // old values between them.
  size_t callers = 0;
  for (uint32_t w = 0; w < sample.words && callers < kCallers; ++w)
    if (const Module* module = place(sample.stack[w])) {
      file << ' ' << module->name << '+' << sample.stack[w] - module->begin;
      ++callers;
    }
  file << std::dec << '\n';
}

std::string NameOf(const Thread& thread) {
  std::string out;
  PWSTR name = nullptr;
  if (SUCCEEDED(GetThreadDescription(thread.handle, &name))) {
    if (name) out = rex::string::ToUTF8(reinterpret_cast<const char16_t*>(name));
    LocalFree(name);
  }
  return out;
}

void Write(std::ofstream& file, int number, uint64_t frame, double ms, double usual_ms,
           const std::vector<Thread>& threads, const Samples& samples, size_t count) {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  file << "hitch " << number << " frame " << frame << " ms " << ms << " usual_ms " << usual_ms
       << " unix_ms " << std::chrono::duration_cast<std::chrono::milliseconds>(now).count() << '\n';
  for (size_t t = 0; t < std::min(kThreads, threads.size()); ++t) {
    file << "thread " << t << " id " << threads[t].id;
    if (const std::string name = NameOf(threads[t]); !name.empty()) file << " name " << name;
    file << '\n';
  }
  for (size_t i = 0; i < count; ++i) WriteSample(file, samples[i]);
  file << std::dec << std::flush;
}

// While the game stays well below the chosen frame rate: 50 times a second, where the
// busiest threads are, and every second how busy each is and how long the frames take.
// Each thread only stands still for some microseconds.
void WatchSlowStretches(std::stop_token stop, const std::filesystem::path& path) {
  constexpr auto kPause = std::chrono::milliseconds(20);
  constexpr size_t kBusiest = 8;
  constexpr int kMostRounds = 15000;  // Five minutes of it.
  std::ofstream file;
  std::vector<Thread> threads;
  std::vector<uint64_t> cycles;
  std::vector<size_t> busiest;
  const auto samples = std::make_unique<std::array<Sample, kBusiest>>();
  uint64_t frames = IronManFramesEnded();
  auto counted = Clock::now(), listed = counted - std::chrono::minutes(1);
  bool slow = false;
  int rounds = 0;
  while (!stop.stop_requested() && rounds < kMostRounds) {
    std::this_thread::sleep_for(kPause);
    const auto now = Clock::now();
    if (slow) {
      size_t count = 0;
      for (const size_t t : busiest) {
        Sample& sample = (*samples)[count];
        sample.thread = uint32_t(t);
        sample.round = uint32_t(rounds);
        sample.words = 0;
        if (Take(threads[t], sample)) ++count;
      }
      for (size_t i = 0; i < count; ++i) WriteSample(file, (*samples)[i]);
      ++rounds;
    }
    const double seconds = std::chrono::duration<double>(now - counted).count();
    if (seconds < 1) continue;

    const uint64_t ended = IronManFramesEnded();
    const double ms = ended > frames ? seconds * 1000 / double(ended - frames) : 0;
    slow = ms > FrameSeconds() * 1000 * 1.35 && ms < kLoading;
    frames = ended;
    counted = now;
    if (now - listed > std::chrono::seconds(10)) {
      CloseThreads(threads);
      threads = OpenThreads();
      cycles.assign(threads.size(), 0);
      listed = now;
      for (size_t t = 0; t < threads.size(); ++t) {
        ULONG64 used = 0;
        QueryThreadCycleTime(threads[t].handle, &used);
        cycles[t] = used;
      }
      // Which are busy is only known in a second.
      busiest.clear();
      continue;
    }
    std::vector<std::pair<uint64_t, size_t>> used;
    for (size_t t = 0; t < threads.size(); ++t) {
      ULONG64 total = 0;
      if (!QueryThreadCycleTime(threads[t].handle, &total)) continue;
      used.emplace_back(total - cycles[t], t);
      cycles[t] = total;
    }
    std::ranges::sort(used, std::greater<>());
    if (used.size() > kBusiest) used.resize(kBusiest);
    busiest.clear();
    for (const auto& [_, t] : used) busiest.push_back(t);
    if (!slow) continue;
    if (!file.is_open()) file.open(path);
    const auto wall = std::chrono::system_clock::now().time_since_epoch();
    file << "second frame_ms " << ms << " unix_ms "
         << std::chrono::duration_cast<std::chrono::milliseconds>(wall).count() << '\n';
    for (const auto& [mega, t] : used)
      file << "busy " << t << " id " << threads[t].id << " mcycles " << mega / 1000000 << " name "
           << NameOf(threads[t]) << '\n';
    file << std::flush;
  }
  CloseThreads(threads);
}

}  // namespace

void WatchSlowFrames(std::stop_token stop) {
  // Looking at all threads takes milliseconds itself, so this is only for a search.
  const auto wanted = rex::platform::GetEnvironmentValue("IRONMAN_SLOW_FRAMES").value_or("0");
  const auto folder = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT");
  if (!folder) return;
  if (wanted == "2") {
    REXLOG_INFO("IronMan: watching for slow stretches");
    WatchSlowStretches(stop, std::filesystem::path(rex::string::to_path(*folder)) / "slow-stretches.txt");
    return;
  }
  if (wanted != "1") return;
  std::ofstream file;
  const auto samples = std::make_unique<Samples>();
  std::vector<Thread> threads = OpenThreads();
  auto listed = Clock::now();
  int hitches = 0;
  size_t count = 0;
  uint32_t round = 0;
  double usual_ms = 0;
  uint64_t last = IronManFramesEnded();
  auto changed = Clock::now(), looked = changed, written = changed;
  while (!stop.stop_requested() && hitches < kMostHitches) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const uint64_t frames = IronManFramesEnded();
    const auto now = Clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - changed).count();
    if (frames == last) {
      // Still the same frame.
      if (usual_ms > 0 && round < kRounds && ms > usual_ms * kHitch && ms > usual_ms + kHitchMore &&
          now - written > std::chrono::milliseconds(500) && now - looked >= std::chrono::milliseconds(2)) {
        for (size_t t = 0; t < std::min(kThreads, threads.size()); ++t) {
          Sample& sample = (*samples)[count];
          sample.thread = uint32_t(t);
          sample.round = round;
          sample.words = 0;
          if (Take(threads[t], sample)) ++count;
        }
        ++round;
        looked = now;
      }
      continue;
    }
    if (count && ms < kLoading) {
      if (!file.is_open())
        file.open(std::filesystem::path(rex::string::to_path(*folder)) / "slow-frames.txt");
      Write(file, hitches++, last, ms, usual_ms, threads, *samples, count);
      written = Clock::now();
    }
    // A new frame rate is soon the usual one, a single hitch hardly counts.
    const double each = ms / double(frames - last);
    usual_ms = usual_ms > 0 ? usual_ms + 0.05 * (std::min(each, 2 * usual_ms) - usual_ms) : each;
    count = 0;
    round = 0;
    last = frames;
    changed = Clock::now();
    if (changed - listed > std::chrono::seconds(10)) {
      CloseThreads(threads);
      threads = OpenThreads();
      listed = Clock::now();
      last = IronManFramesEnded();
      changed = listed;
    }
  }
  CloseThreads(threads);
}

}  // namespace ironman
