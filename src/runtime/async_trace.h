// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once
#include <deque>
#include <streambuf>
namespace ironman_trace {
class Writer {
public:
  struct Sink {
    std::ofstream file;
    bool opened = false;
  };

private:
  struct Item {
    std::shared_ptr<Sink> sink;
    std::string data;
    bool flush, close;
  };
  std::mutex mutex;
  std::condition_variable ready;
  std::deque<Item> pending;
  std::thread worker;
  bool stopping = false;
  uint64_t queued = 0;
  std::atomic<uint64_t> peak{0}, written{0}, dropped{0}, errors{0},
      slowest_ns{0};

public:
  ~Writer() { Finish(); }
  void Push(std::shared_ptr<Sink> sink, std::string data, bool flush,
            bool close) {
    std::lock_guard lock(mutex);
    if (!worker.joinable()) {
      stopping = false;
      worker = std::thread([this] {
        for (;;) {
          Item item;
          {
            std::unique_lock lock(mutex);
            ready.wait(lock, [this] { return stopping || !pending.empty(); });
            if (pending.empty())
              return;
            item = std::move(pending.front());
            pending.pop_front();
            queued -= item.data.size();
          }
          const auto start = std::chrono::steady_clock::now();
          if (!item.data.empty())
            item.sink->file.write(item.data.data(),
                                  std::streamsize(item.data.size()));
          if (item.flush)
            item.sink->file.flush();
          if (!item.sink->file)
            ++errors;
          else
            written += item.data.size();
          if (item.close)
            item.sink->file.close();
          const uint64_t ns =
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now() - start)
                  .count();
          auto old = slowest_ns.load();
          while (old < ns && !slowest_ns.compare_exchange_weak(old, ns)) {
          }
        }
      });
    }
    // Do not block the game on a broken/full disk. Any loss is explicit and
    // disqualifies verification; close/flush control messages are retained.
    if (queued + data.size() > 32ull * 1024 * 1024) {
      dropped += data.size();
      data.clear();
    }
    queued += data.size();
    peak.store(std::max(peak.load(), queued));
    pending.push_back({std::move(sink), std::move(data), flush, close});
    ready.notify_one();
  }
  void OpenError() { ++errors; }
  void Finish() {
    {
      std::lock_guard lock(mutex);
      stopping = true;
    }
    ready.notify_all();
    if (worker.joinable())
      worker.join();
  }
  void Report(const std::filesystem::path &folder) {
    std::ofstream out(folder / "async-logs.json");
    out << "{\"payload_bytes_written\":" << written.load()
        << ",\"dropped_bytes\":" << dropped.load()
        << ",\"write_errors\":" << errors.load()
        << ",\"peak_queued_bytes\":" << peak.load()
        << ",\"slowest_background_io_ms\":" << slowest_ns.load() * 1e-6
        << ",\"drained\":true}";
  }
};
// Defined before Renderer, so stream destruction also precedes writer teardown.
inline Writer writer;
class Buffer final : public std::streambuf {
  std::shared_ptr<Writer::Sink> sink;
  std::array<char, 65536> bytes;
  void Send(bool flush, bool close) {
    if (!sink)
      return;
    writer.Push(sink, std::string(pbase(), pptr()), flush, close);
    setp(bytes.data(), bytes.data() + bytes.size());
  }

protected:
  std::streamsize xsputn(const char *data, std::streamsize count) override {
    if (!sink)
      return 0;
    const auto original = count;
    while (count) {
      if (pptr() == epptr())
        Send(false, false);
      const auto n = std::min(count, std::streamsize(epptr() - pptr()));
      std::memcpy(pptr(), data, size_t(n));
      pbump(int(n));
      data += n;
      count -= n;
    }
    return original;
  }
  int_type overflow(int_type c) override {
    if (!sink)
      return traits_type::eof();
    Send(false, false);
    if (!traits_type::eq_int_type(c, traits_type::eof())) {
      *pptr() = traits_type::to_char_type(c);
      pbump(1);
    }
    return traits_type::not_eof(c);
  }
  int sync() override {
    Send(true, false);
    return 0;
  }

public:
  Buffer() { setp(bytes.data(), bytes.data() + bytes.size()); }
  ~Buffer() { Close(); }
  bool Open(const std::filesystem::path &path, std::ios::openmode mode) {
    Close();
    sink = std::make_shared<Writer::Sink>();
    sink->file.open(path, mode | std::ios::out);
    sink->opened = sink->file.is_open();
    if (!sink->opened)
      writer.OpenError();
    else
      writer.Push(sink, {}, false, false); // Start I/O worker before gameplay.
    return sink->opened;
  }
  bool IsOpen() const { return sink && sink->opened; }
  void Close() {
    if (sink) {
      Send(true, true);
      sink.reset();
    }
  }
};
class Stream final : public std::ostream {
  Buffer buffer;

public:
  Stream() : std::ostream(nullptr) {
    rdbuf(&buffer);
    clear();
  }
  void open(const std::filesystem::path &path,
            std::ios::openmode mode = std::ios::out | std::ios::trunc) {
    clear();
    if (!buffer.Open(path, mode))
      setstate(std::ios::failbit);
  }
  bool is_open() const { return buffer.IsOpen(); }
  void close() { buffer.Close(); }
};
} // namespace ironman_trace
