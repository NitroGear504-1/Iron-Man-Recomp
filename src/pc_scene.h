// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <atomic>
#include <cstdint>
#include <string_view>

namespace ironman::controls::scene {
// The front end stays alive under HUB movies. In the level, ui_hud can
// already exist while an intro is still playing. Only track the HUB movies,
// level intros and the cutscenes inside and at the end of a level. Menu backgrounds and suit previews also use SFD.
enum class Clip : uint32_t { None, Hub, Intro, Scene };
inline Clip Classify(std::string_view path) {
  const auto slash=path.find_last_of("/\\");
  if(slash!=path.npos) path.remove_prefix(slash+1);
  char lower[32]{};
  if(path.size()<10 || path.size()>=sizeof(lower)) return Clip::None;
  for(std::size_t i=0;i<path.size();++i) {
    char c=path[i];
    lower[i]=c>='A' && c<='Z' ? char(c-'A'+'a') : c;
  }
  std::string_view name(lower,path.size());
  if(name=="hub_09and10.sfd") return Clip::Hub;
  const bool hub=name.starts_with("hub_") && name.ends_with(".sfd");
  const bool level=name.starts_with("igcscene") && name.ends_with(".sfd");
  if(!hub && !level) return Clip::None;
  name.remove_prefix(hub ? 4 : 8);
  name.remove_suffix(4);
  std::string_view kind;
  if(level) {
    const auto split=name.find('_');
    if(split==name.npos) return Clip::None;
    kind=name.substr(split+1);
    name=name.substr(0,split);
  }
  if(name.empty() || name.size()>2 || name.find_first_not_of("0123456789")!=name.npos)
    return Clip::None;
  if(hub) return Clip::Hub;
  if(kind=="intro") return Clip::Intro;
  if(kind=="boss" || kind=="outro" || kind=="hero" || kind=="outro_hero" ||
     kind=="lasertower") return Clip::Scene;
  return Clip::None;
}

// One foreground clip. The guest handle and phase travel together so
// unrelated closes cannot clear a new movie. Host warm-file reads never
// reach this path. Opening for metadata alone does not activate a movie.
inline std::atomic<bool> enabled{false};
inline constexpr uint64_t streaming=uint64_t{1}<<40;
inline std::atomic<uint64_t> file{0};
inline Clip Playing() {
  const auto value=file.load();
  return value&streaming ? Clip(uint32_t((value>>32)&255)) : Clip::None;
}
inline void Open(uint32_t handle, Clip clip) {
  if(handle && clip!=Clip::None) file.store((uint64_t(clip)<<32)|handle);
}
inline bool Read(uint32_t handle,uint32_t bytes) {
  auto value=file.load();
  return handle && uint32_t(value)==handle && !(value&streaming) && bytes>=2048 &&
         file.compare_exchange_strong(value,value|streaming);
}
inline bool Close(uint32_t handle) {
  auto value=file.load();
  return handle && uint32_t(value)==handle && file.compare_exchange_strong(value,0);
}

// A new, authoritative page can appear before the decoder closes its file.
// Retire the old stream without discarding a different pending open.
inline void Retire(Clip previous) {
  auto value=file.load();
  if((value&streaming) && Clip(uint32_t((value>>32)&255))==previous)
    file.compare_exchange_strong(value,0);
}

// Zero disables observation. Count completed player-camera updates only
// after HUD creation, resetting on a blend or another movie. No timer
// guesses the length of the movie and the camera never takes a UI lock.
inline std::atomic<unsigned> frames{0};
inline void Watch(bool enable) { frames.store(enable?1u:0u); }
inline bool Ready() { return frames.load()>=4 && Playing()==Clip::None; }
inline void CameraFrame(bool player) {
  auto n=frames.load();
  if(n) frames.compare_exchange_strong(n,player && Playing()==Clip::None ? (n<4?n+1:4) : 1);
}
} // namespace ironman::controls::scene
