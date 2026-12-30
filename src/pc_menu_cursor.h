// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <atomic>
#if defined(_WIN32)
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#endif
#include <cmath>
#include <chrono>
#include <array>
#include <cstdint>
#include <vector>

namespace ironman::controls::cursor {
// The four emitter arcs advance by one quadrant in 16 ticks. The next
// frame wraps seamlessly. All shapes share the same arrow tip and hotspot.
inline constexpr int phases=16, variants=5;
inline constexpr int frameMs=33;
inline std::int64_t TimeMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct Animation {
  int target=0;
  std::int64_t entered=0;
  int Frame(std::int64_t now,int hit) {
    if(target!=hit) { target=hit; entered=now; }
    // One brief expansion on entry. Keeping the mouse still never repeats it.
    constexpr int pulse[]={1,2,3,4,4,3,2,1};
    const auto age=(now-entered)/frameMs;
    const int variant=!hit ? 0 : age>=0 && age<8 ? pulse[age] : 1;
    return variant*phases+int((now/frameMs)%phases);
  }
};

inline std::uint32_t Sample(float x,float y,int frame) {
  const int variant=frame/phases;
  const bool hot=variant!=0;
  const float bump=variant>1 ? (variant-1)/3.f : 0.f;
  const float dx=x-21, dy=y-24;
  const float r=std::sqrt(dx*dx+dy*dy)/(1.f+.14f*bump);
  const float turn=(frame%phases)*1.57079633f/phases;
  if(r<10.8f) {
    const float a=std::atan2(dy,dx);
    // White core, electric blue glass and a counter-rotating inner ring.
    if(r<2.8f) return 0xfff4ffff;
    if(r<4.2f) return hot ? 0xff8cffff : 0xff55dcff;
    if(r<5.4f) return std::cos(8*a+8*turn)>.58f ? 0xff7aefff : 0xff04456f;
    if(r<6.2f) return 0xff091528;
    if(r<8.6f) {
      const float wave=4*(a-turn);
      if(std::cos(wave)>.70f) return 0xff103458;
      if(std::sin(wave)>.48f) return 0xffeaffff;
      return hot ? 0xff61f5ff : 0xff0eaeff;
    }
    if(r<9.4f) return 0xff0a1830;
    if(r<10.1f) return hot ? 0xffbaffff : 0xffeda44b;
    return 0xff100e1e;
  }
  // Two intersecting tapered plates, with the notch open at the rear.
  const float u=(x-1)/(1.f+.085f*bump), v=(y-1)/(1.f+.085f*bump);
  const float d=(std::min)({u-.21f*v, v-.58f*u, 32.f-u-.15f*v,
                            36.f-v-.24f*u, (std::max)(16.f-u,18.f-v)});
  if(d>=0) {
    if(d<1.05f) return 0xff100d16;
    if(d<2.3f) return v>u?0xffffd381:0xfffff4d0;
    if(d<3.2f) return 0xff9b592b;
    if(v>1.5f*u) return 0xff7d0b1a;
    if(v>1.1f*u) return 0xffc3222c;
    return 0xfff44838;
  }
  // Premultiplied glow, fading smoothly to the transparent edge.
  const float fade=(std::max)(0.f,1.f-(r-10.8f)/(hot?5.f:3.6f));
  const auto alpha=unsigned((hot?210:135)*fade*fade);
  return (alpha<<24)|((alpha/12)<<16)|((alpha*3/4)<<8)|alpha;
}

// RT_CURSOR data: hotspot, a bottom-up 32-bit BGRA DIB and a padded AND
// mask. Supersample edges in premultiplied alpha at the requested size.
inline std::vector<std::uint32_t> Resource(int size,int frame) {
  const int stride=(size+31)/32;
  std::vector<std::uint32_t> data(11+size*(size+stride));
  const auto tip=std::uint32_t((size*2+20)/40);
  data[0]=tip | (tip<<16);
  data[1]=40; data[2]=size; data[3]=2*size; data[4]=1u|(32u<<16);
  auto* mask=reinterpret_cast<unsigned char*>(data.data()+11+size*size);
  for(int y=0;y<size;y++) for(int x=0;x<size;x++) {
    unsigned a=0,r=0,g=0,b=0;
    for(int j=0;j<4;j++) for(int i=0;i<4;i++) {
      auto c=Sample((x+(i+.5f)/4)*40/size,(y+(j+.5f)/4)*40/size,frame);
      a+=c>>24; r+=(c>>16)&255; g+=(c>>8)&255; b+=c&255;
    }
    const int row=size-1-y;
    data[11+row*size+x]=((a/16)<<24)|((r/16)<<16)|((g/16)<<8)|(b/16);
    if(!a) mask[row*stride*4+x/8]|=0x80u>>(x%8);
  }
  return data;
}

#if defined(_WIN32)
class Theme {
  std::array<HCURSOR,phases*variants> shapes{};
  Animation animation;
  const int size=std::clamp(::GetSystemMetrics(SM_CXCURSOR)*5/4,32,96);
 public:
  Theme()=default;
  Theme(const Theme&)=delete;
  Theme& operator=(const Theme&)=delete;
  ~Theme() { for(auto shape:shapes) if(shape) ::DestroyCursor(shape); }
  bool Owns(HCURSOR handle) const {
    return handle && std::find(shapes.begin(),shapes.end(),handle)!=shapes.end();
  }
  void Show(int hit) {
    const int frame=animation.Frame(TimeMs(),hit);
    auto& shape=shapes[frame];
    if(!shape) {
      auto pixels=Resource(size,frame);
      shape=::CreateIconFromResourceEx(reinterpret_cast<PBYTE>(pixels.data()),static_cast<DWORD>(pixels.size()*4),
          FALSE,0x00030000,size,size,LR_DEFAULTCOLOR);
    }
    auto visible=shape ? shape : ::LoadCursorW(nullptr,MAKEINTRESOURCEW(hit?32649:32512));
    if(visible && ::GetCursor()!=visible) ::SetCursor(visible);
  }
};

// SDL normally restores its own arrow at WM_SETCURSOR, before a motion
// event is dispatched. Handle that request on the game's UI thread only.
inline std::atomic<int> hot{0};
inline std::atomic<bool> refreshPending{false};
inline std::atomic<bool> enabled{false};
inline std::atomic<HWND> owner{nullptr};
inline Theme& Current() {
  static Theme theme;
  return theme;
}
inline void Release() {
  if(Current().Owns(::GetCursor())) ::SetCursor(::LoadCursorW(nullptr,MAKEINTRESOURCEW(32512)));
}
inline LRESULT CALLBACK WindowProc(HWND window,UINT msg,WPARAM w,LPARAM l,
                                   UINT_PTR id,DWORD_PTR) {
  if(msg==WM_NCDESTROY) {
    Release();
    ::RemoveWindowSubclass(window,WindowProc,id);
    HWND old=window;
    owner.compare_exchange_strong(old,nullptr);
  } else if(msg==WM_SETCURSOR && LOWORD(l)==HTCLIENT &&
            reinterpret_cast<HWND>(w)==window && enabled.load() &&
            ::GetForegroundWindow()==window) {
    Current().Show(hot.load());
    return TRUE;
  }
  return ::DefSubclassProc(window,msg,w,l);
}
// Called by UI tasks only. No references to the input listener are kept
// by the window and a replacement window gets its own registration.
inline bool Attach(HWND window) {
  auto old=owner.load();
  if(old==window) return window!=nullptr;
  if(old) {
    ::RemoveWindowSubclass(old,WindowProc,1);
    owner.store(nullptr);
    Release();
  }
  if(!window || !::SetWindowSubclass(window,WindowProc,1,0)) return false;
  owner.store(window);
  return true;
}
inline bool ClientPoint(POINT& p) {
  const auto window=owner.load();
  if(!window || ::GetForegroundWindow()!=window || !::GetCursorPos(&p) ||
     ::WindowFromPoint(p)!=window || !::ScreenToClient(window,&p)) return false;
  RECT bounds{};
  return ::GetClientRect(window,&bounds) && ::PtInRect(&bounds,p);
}
inline void Refresh() {
  POINT pos{};
  if(enabled.load() && ClientPoint(pos)) Current().Show(hot.load());
  else Release();
}
#endif
} // namespace ironman::controls::cursor
