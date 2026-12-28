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
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <rex/platform/process.h>
#include <rex/string/text.h>

#include "renderer/d3d12/bridge.h"
#include "runtime/frame_rate.h"

namespace ironman {
namespace {

using Clock = std::chrono::steady_clock;

constexpr double kSlow = 1.2;         // Times the length of a frame at the chosen rate.
constexpr int kSlowInRow = 4;
constexpr size_t kThreads = 4;        // Those that used the most processor time.
constexpr size_t kSamples = 500;      // Of each thread, one about every 2 ms.
constexpr size_t kStackWords = 512;   // Looked at for return addresses.
constexpr size_t kCallers = 10;
constexpr int kMostReports = 24;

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
  uint64_t cycles = 0;
};

struct Sample {
  uint32_t thread = 0, words = 0;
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

uint64_t Cycles(HANDLE thread) {
  ULONG64 cycles = 0;
  QueryThreadCycleTime(thread, &cycles);
  return cycles;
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

void Report(std::ofstream& file, int number, double slow_ms) {
  static const std::array<Module, 3> modules = {
      FindModule(nullptr, "exe"), FindModule("ironman_native_backend.dll", "backend"),
      FindModule("rexgpu-xenos-null.dll", "gpu")};
  static const auto samples = std::make_unique<std::array<Sample, kSamples * kThreads>>();

  auto threads = OpenThreads();
  for (auto& thread : threads) thread.cycles = Cycles(thread.handle);
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  for (auto& thread : threads) thread.cycles = Cycles(thread.handle) - thread.cycles;
  std::ranges::sort(threads, [](const Thread& a, const Thread& b) { return a.cycles > b.cycles; });

  const size_t watched = std::min(kThreads, threads.size());
  const uint64_t first_frame = IronManFramesEnded();
  const auto start = Clock::now();
  size_t count = 0;
  for (size_t n = 0; n < kSamples && Clock::now() - start < std::chrono::seconds(2); ++n) {
    for (size_t t = 0; t < watched; ++t) {
      Sample& sample = (*samples)[count];
      sample.thread = uint32_t(t);
      sample.words = 0;
      if (Take(threads[t], sample)) ++count;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
  const uint64_t frames = IronManFramesEnded() - first_frame;

  file << "report " << number << " frame " << first_frame << " slow_ms " << slow_ms
       << " during_ms " << (frames ? seconds * 1000 / double(frames) : 0.0) << '\n';
  for (size_t t = 0; t < std::min<size_t>(12, threads.size()); ++t) {
    file << "thread " << t << " id " << threads[t].id << " mcycles " << threads[t].cycles / 1000000;
    PWSTR name = nullptr;
    if (SUCCEEDED(GetThreadDescription(threads[t].handle, &name))) {
      if (name && *name)
        file << " name " << rex::string::ToUTF8(reinterpret_cast<const char16_t*>(name));
      LocalFree(name);
    }
    file << '\n';
  }
  const auto place = [&](uintptr_t address) {
    for (const auto& module : modules)
      if (address >= module.begin && address < module.end) return &module;
    return static_cast<const Module*>(nullptr);
  };
  file << std::hex;
  for (size_t i = 0; i < count; ++i) {
    const Sample& sample = (*samples)[i];
    file << sample.thread;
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
    file << '\n';
  }
  file << std::dec << std::flush;
  for (const auto& thread : threads) CloseHandle(thread.handle);
}

}  // namespace

void WatchSlowFrames(std::stop_token stop) {
  if (rex::platform::GetEnvironmentValue("IRONMAN_SLOW_FRAMES").value_or("1") == "0") return;
  const auto folder = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_OUTPUT");
  if (!folder) return;
  std::ofstream file;
  int reports = 0, slow = 0;
  double slow_ms = 0;
  uint64_t last = IronManFramesEnded();
  auto changed = Clock::now();
  while (!stop.stop_requested() && reports < kMostReports) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const uint64_t frames = IronManFramesEnded();
    if (frames == last) continue;
    const auto now = Clock::now();
    const double ms =
        std::chrono::duration<double, std::milli>(now - changed).count() / double(frames - last);
    last = frames;
    changed = now;
    // A single long frame is loading, not a dip.
    slow = ms > kSlow * FrameSeconds() * 1000 && ms < 200 ? slow + 1 : 0;
    slow_ms = slow > 1 ? slow_ms + ms : ms;
    if (slow < kSlowInRow) continue;
    if (!file.is_open())
      file.open(std::filesystem::path(rex::string::to_path(*folder)) / "slow-frames.txt");
    Report(file, reports++, slow_ms / slow);
    slow = 0;
    last = IronManFramesEnded();
    changed = Clock::now();
  }
}

}  // namespace ironman
