// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <rex/hid/input_system.h>
#include <string_view>
#include <rex/path_settings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <locale>
#include <memory>
#include <string>
#include <vector>

namespace ironman::camera_control { void SetPcLook(float, bool); }
namespace ironman::native_mouse { void SetPcLook(float, bool); }

namespace ironman::controls {
namespace fs = std::filesystem;
using Input = rex::hid::IInputSystem;
struct Row { const char* name; const char* label; int key; };
inline constexpr Row rows[] = {
  {"lstick_up","MOVE FORWARD",'W'}, {"lstick_down","MOVE BACK",'S'},
  {"lstick_left","MOVE LEFT",'A'}, {"lstick_right","MOVE RIGHT",'D'},
  {"lstick_press","LEFT STICK",'F'}, {"rstick_press","RIGHT STICK",'G'},
  {"dpad_up","D-PAD UP",38}, {"dpad_down","D-PAD DOWN",40},
  {"dpad_left","D-PAD LEFT",37}, {"dpad_right","D-PAD RIGHT",39},
  {"a","A / SELECT",32}, {"b","B / CANCEL",27}, {"x","X BUTTON",'X'}, {"y","Y BUTTON",'Y'},
  {"left_shoulder","LEFT BUMPER",'Q'}, {"right_shoulder","RIGHT BUMPER",'E'},
  {"left_trigger","LT + RMB",'Z'}, {"right_trigger","RT + LMB",'C'},
  {"back","BACK",9}, {"start","START",13}
};
inline constexpr int count = 20;
static_assert(std::size(rows)==count);
// Platform-neutral ReXGlue VirtualKey codes. Function keys stay reserved.
inline constexpr std::array<int,55> keys = {
  65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,
  48,49,50,51,52,53,54,55,56,57,32,13,27,9,8,37,38,39,40,160,161,162,163,36,35,33,34,45,46
};
inline bool Allowed(int key) {
  return std::find(keys.begin(),keys.end(),key)!=keys.end();
}
struct Profile {
  std::array<int,count> keys{};
  float speed = 1;
  bool invert = false;
  Profile() { for (int i=0;i<count;++i) keys[i]=rows[i].key; }
  int Assign(int i,int key) {
    int other=-1;
    for(int j=0;j<count;++j) if(j!=i && keys[j]==key) {
      other=j;
      keys[j]=keys[i];
      break;
    }
    keys[i]=key;
    return other;
  }
};
inline bool Read(std::istream& in, Profile& out) {
  in.imbue(std::locale::classic());
  Profile p;
  std::string token;
  if (!(in>>token>>p.speed>>p.invert) || token!="PC1" ||
      !std::isfinite(p.speed) || p.speed<0.01f || p.speed>100.f) return false;
  std::array<bool,256> used{};
  for(int i=0;i<count;++i) {
    int key;
    if (!(in>>token>>key) || token!=rows[i].name || !Allowed(key) || used[key]) return false;
    p.keys[i]=key;
    used[key]=true;
  }
  if (in>>token || !in.eof() || in.bad()) return false;
  out=p;
  return true;
}
inline bool Write(const fs::path& path,const Profile& p) {
  std::error_code ec;
  if(path.empty()) return false;
  fs::create_directories(path.parent_path(),ec);
  if(ec) return false;
  auto tmp=path;
  tmp+=".tmp";
  std::ofstream out(tmp,std::ios::trunc);
  out.imbue(std::locale::classic());
  out<<"PC1 "<<p.speed<<" "<<p.invert<<'\n';
  for(int i=0;i<count;++i) out<<rows[i].name<<" "<<p.keys[i]<<'\n';
  out.close();
  if(!out) return false;
  fs::rename(tmp,path,ec);
  return !ec;
}
struct Session {
  Input& input;
  Profile current;
  fs::path path;
  std::array<size_t,count> ids{};
  bool ready=false;
  std::string notice;
  explicit Session(Input& in):input(in) {
    auto& settings=in.GetSettings();
    current.speed=static_cast<float>(settings.mnk_sensitivity.Get());
    current.invert=settings.mnk_invert_y.Get();
    auto config=REX_PATHS().config_file.Get();
    if(!config.empty()) path=fs::path(config).parent_path()/"IronMan.controls";
    auto& binds=in.GetKeyBindings();
    for(int i=0;i<count;++i) {
      auto id=binds.FindBySetting(std::string("hid.keybind_")+rows[i].name);
      if(!id) return;
      ids[i]=*id;
    }
    ready=true;
    std::ifstream file(path);
    Profile p;
    if(file && (!Read(file,p) || !Apply(p,false))) notice="Could not load IronMan.controls. Using launch settings.";
  }
  bool Apply(const Profile& p,bool save) {
    if(!ready) return false;
    auto& bindings=input.GetKeyBindings();
    auto& settings=input.GetSettings();
    std::array<std::vector<rex::InputSource>,count> old;
    for(int i=0;i<count;++i) old[i]=bindings.GetSources(ids[i]);
    const auto speed=settings.mnk_sensitivity.Get();
    const auto invert=settings.mnk_invert_y.Get();
    auto rollback=[&] {
      for(int i=0;i<count;++i) bindings.SetSources(ids[i],old[i]);
      (void)settings.mnk_sensitivity.Set(speed);
      (void)settings.mnk_invert_y.Set(invert);
      return false;
    };
    for(int i=0;i<count;++i) {
      std::vector<rex::InputSource> sources(1);
      sources[0].code=static_cast<std::uint16_t>(p.keys[i]);
      // Keep the two mouse triggers, including the right-click hover gesture.
      if(i==16 || i==17) {
        sources.emplace_back();
        sources.back().code=static_cast<std::uint16_t>(i==16 ? rex::VirtualKey::kRButton : rex::VirtualKey::kLButton);
      }
      if(!bindings.SetSources(ids[i],sources) || bindings.GetSources(ids[i])!=sources) return rollback();
    }
    if(!settings.mnk_sensitivity.Set(p.speed) || !settings.mnk_invert_y.Set(p.invert)) return rollback();
    if(save && !Write(path,p)) return rollback();
    camera_control::SetPcLook(p.speed,p.invert);
    native_mouse::SetPcLook(p.speed,p.invert);
    current=p;
    notice.clear();
    return true;
  }
};
} // namespace ironman::controls
