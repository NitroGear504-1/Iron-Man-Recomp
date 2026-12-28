// SPDX-License-Identifier: GPL-3.0-only
#include "warm_files.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/platform/process.h>
#include <rex/string/text.h>

#include "warm_order.h"

namespace ironman {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kPiece = 1 << 20;
// The title closes the files of a level some time after the next one was chosen, and until
// then Windows keeps them. So this asks twice.
constexpr std::chrono::seconds kLetGo[] = {std::chrono::seconds(15), std::chrono::seconds(60)};

std::mutex mutex;
std::condition_variable_any changed;
std::string level;

class File {
 public:
  File(const std::filesystem::path& path, DWORD flags)
      : handle_(CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, flags, nullptr)) {}
  ~File() {
    if (*this) CloseHandle(handle_);
  }
  File(const File&) = delete;
  File& operator=(const File&) = delete;
  explicit operator bool() const { return handle_ != INVALID_HANDLE_VALUE; }
  HANDLE Get() const { return handle_; }

 private:
  HANDLE handle_;
};

std::string ReadAll(const std::filesystem::path& path) {
  std::string out;
  const File file(path, FILE_ATTRIBUTE_NORMAL);
  if (!file) return out;
  std::vector<char> piece(1 << 16);
  DWORD got = 0;
  while (out.size() < (8u << 20) &&
         ReadFile(file.Get(), piece.data(), DWORD(piece.size()), &got, nullptr) && got)
    out.append(piece.data(), got);
  return out;
}

// The memory in which Windows keeps files, in MB.
uint64_t FileMemory() {
  PERFORMANCE_INFORMATION info{};
  info.cb = sizeof(info);
  if (!K32GetPerformanceInfo(&info, sizeof(info))) return 0;
  return uint64_t(info.SystemCache) * info.PageSize >> 20;
}

std::string Played() {
  std::lock_guard lock(mutex);
  return level;
}

// Reads a file to its end, or until another level is played. Returns what it read.
uint64_t ReadAhead(const std::filesystem::path& path, const std::string& played,
                   const std::stop_token& stop) {
  const File file(path, FILE_ATTRIBUTE_NORMAL);
  if (!file) return 0;
  // Behind the reads of the title.
  FILE_IO_PRIORITY_HINT_INFO hint{IoPriorityHintLow};
  SetFileInformationByHandle(file.Get(), FileIoPriorityHintInfo, &hint, sizeof(hint));
  static std::vector<uint8_t> piece(kPiece);  // One thread uses this.
  uint64_t total = 0;
  DWORD got = 0;
  while (!stop.stop_requested() && Played() == played &&
         ReadFile(file.Get(), piece.data(), kPiece, &got, nullptr) && got)
    total += got;
  return total;
}

// Windows drops what it keeps of a file when it is opened like this and nobody else has it
// open.
void LetGo(const std::filesystem::path& path) { const File file(path, FILE_FLAG_NO_BUFFERING); }

}  // namespace

void WarmLevel(std::string_view name) {
  {
    std::lock_guard lock(mutex);
    if (level == name) return;
    level = name;
  }
  changed.notify_all();
}

void WarmFiles(std::stop_token stop) {
  if (rex::platform::GetEnvironmentValue("IRONMAN_WARM_FILES").value_or("1") == "0") return;
  const auto folder = rex::platform::GetEnvironmentValue("IRONMAN_GAME_FILES");
  if (!folder || folder->empty()) return;
  const std::filesystem::path root = rex::string::to_path(*folder);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);

  struct Leaving {
    Clock::time_point when;
    std::vector<std::string> files;
  };
  std::string played;
  std::vector<std::string> files, held;  // Of this level, and all that was read.
  size_t next = 0;
  std::deque<Leaving> leaving;
  uint64_t total = 0;
  auto start = Clock::now();
  while (!stop.stop_requested()) {
    if (std::string now = Played(); now != played) {
      played = std::move(now);
      files = LevelFiles(played, ReadAll(root / ("CIS_" + played + ".pkg")));
      next = 0;
      total = 0;
      start = Clock::now();
      if (!held.empty()) {
        leaving.clear();
        for (const auto wait : kLetGo) leaving.push_back({start + wait, held});
      }
    }
    if (!leaving.empty() && Clock::now() >= leaving.front().when) {
      const uint64_t before = FileMemory();
      size_t count = 0;
      for (const auto& name : leaving.front().files)
        if (std::ranges::find(files, name) == files.end()) {
          LetGo(root / name);
          ++count;
        }
      leaving.pop_front();
      if (leaving.empty())
        std::erase_if(held, [&](const auto& name) {
          return std::ranges::find(files, name) == files.end();
        });
      if (count)
        REXLOG_INFO("IronMan: let go of {} files of the last level, Windows keeps {} MB of files, "
                    "{} MB before", count, FileMemory(), before);
      continue;
    }
    if (next < files.size()) {
      const std::string name = files[next++];
      if (std::ranges::find(held, name) == held.end()) held.push_back(name);
      total += ReadAhead(root / name, played, stop);
      if (next == files.size() && Played() == played)
        REXLOG_INFO("IronMan: read {} files of level {} ahead, {} MB in {:.0f} s", files.size(),
                    played, total >> 20,
                    std::chrono::duration<double>(Clock::now() - start).count());
      continue;
    }
    std::unique_lock lock(mutex);
    const auto other = [&] { return level != played; };
    if (leaving.empty())
      changed.wait(lock, stop, other);
    else
      changed.wait_until(lock, stop, leaving.front().when, other);
  }
}

}  // namespace ironman
