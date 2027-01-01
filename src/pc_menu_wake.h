// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <algorithm>

namespace ironman::controls {
// The native menu runs its input handler on pad changes. A consumed wheel
// event or a key release won't reach it. Request an edge only while the
// keyboard editor owns input. Its handler consumes the edge before stock UI.
inline std::atomic<std::int64_t> editorWake{0};
inline std::int64_t MenuMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void WakeEditor(bool pending) {
  editorWake.store(pending ? MenuMillis() : 0, std::memory_order_relaxed);
}
// Ordinary menus already scroll via their native D-pad handlers, including
// lists outside the patched settings scripts. Supply one press and release
// per detent. No lock in the gameplay path when the queue is empty.
class MenuWheel {
  std::atomic<bool> active{false};
  std::mutex mutex;
  int remaining=0, pressed=0;
  std::int64_t next=0, expires=0;
 public:
  bool Active() const { return active.load(); }
  void Clear() {
    std::lock_guard lock(mutex);
    remaining=pressed=0;
    next=expires=0;
    active.store(false);
  }
  // Deliver one native prompt press. Never repeat an accept into the
  // next screen and never overwrite a physical button.
  void Start() { Pulse(0x0010); }
  // Movie loading can briefly stop pad polling. Start this one short
  // press at the first poll, or discard it if the title is still busy.
  void SkipIntro() { Pulse(0x0010, true); }
  void Horizontal(bool right) { Pulse(right ? 0x0008 : 0x0004); }
  void Upgrade() { Pulse(0x4000); }
  void Prompt(bool accept) { Pulse(accept ? 0x1000 : 0x2000); }
 private:
  void Pulse(int button, bool defer=false) {
    std::lock_guard lock(mutex);
    remaining=0;
    pressed=button;
    expires=MenuMillis()+(defer?250:55);
    next=defer ? -1 : expires;
    active.store(true);
  }
 public:
  void Add(int steps) {
    std::lock_guard lock(mutex);
    const auto now=MenuMillis();
    if(pressed>1) pressed=0;
    if(now>=expires || (remaining>0 && steps<0) || (remaining<0 && steps>0))
      remaining=0;
    remaining=std::clamp(remaining+steps,-16,16);
    expires=now+1800;
    active.store(true);
  }
  template<class State> void Poll(State& state) {
    if(!active.load()) return;
    std::lock_guard lock(mutex);
    const auto now=MenuMillis();
    if(now>=expires || std::uint16_t(state.gamepad.buttons)!=0) {
      remaining=pressed=0;
      active.store(false);
      return;
    }
    if(next<0) next=expires=now+90;
    if(now>=next) {
      if(pressed) {
        pressed=0;
        next=now+50;
        return;
      }
      if(!remaining) { active.store(false); return; }
      pressed=remaining>0 ? 1 : -1;
      remaining-=pressed;
      next=now+45;
    }
    if(pressed) {
      state.gamepad.buttons=std::uint16_t(pressed>1 ? pressed : (pressed>0 ? 1 : 2));
      state.packet_number=std::uint32_t(state.packet_number)^0x80000000u;
    }
  }
};
inline MenuWheel menuWheel;

// Wake the event-driven menu handler without sending a navigation or
// confirmation button. Stop as soon as Lua retrieves the pointer event.
// A short release between edges matters if a click follows a hover quickly.
inline std::atomic<std::int64_t> pointerWake{0}, lastPointerPoll{0};
// Settings can be covered by a system dialog which binds Y to device
// selection. Use a thumb click there, never the dialog's A, B or Y.
inline std::atomic<bool> settingsWake{false};
inline void WakePointer(bool pending, bool settings=false) {
  if(!pending) { pointerWake.store(0); return; }
  settingsWake.store(settings);
  pointerWake.store(MenuMillis());
}

template<class State> inline void PollEditorWake(State& state) {
  auto start=editorWake.load(std::memory_order_relaxed);
  if(!start) {
    menuWheel.Poll(state);
    auto since=pointerWake.load();
    if(!since) return;
    const auto now=MenuMillis();
    if(now-since>=250 || std::uint16_t(state.gamepad.buttons)!=0) {
      pointerWake.compare_exchange_strong(since,0);
      return;
    }
    // Most screens already poll each frame. Only wake one that stopped.
    if(now-lastPointerPoll.load()<40) return;
    // A single sample can go to a secondary GetState caller. Keep the
    // edge stable across polls until consumed, with a real release gap.
    if(now<since || ((now-since)/35)%2) return;
    state.gamepad.buttons=std::uint16_t(settingsWake.load() ? 0x0040 : 0x8000);
    state.packet_number=std::uint32_t(state.packet_number)^0x80000000u;
    return;
  }
  if(std::uint16_t(state.gamepad.buttons)!=0) return;
  const auto elapsed=MenuMillis()-start;
  if(elapsed>=600) {
    editorWake.compare_exchange_strong(start,0,std::memory_order_relaxed);
    return;
  }
  if(elapsed<0 || (elapsed/40)%2) return;
  state.gamepad.buttons=std::uint16_t(0x8000); // Y, which the page does nothing with
  state.packet_number=std::uint32_t(state.packet_number)^0x80000000u;
}
} // namespace ironman::controls
