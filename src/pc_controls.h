// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <rex/hid/input_system.h>
#include <string_view>
#include <rex/path_settings.h>
#include "video_settings.h"

#include <algorithm>
#include <array>
#include <charconv>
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
// The key settings in IronMan.toml, in the order of rows.
inline auto KeySettings(GameSettings& s) {
  return std::array{
      &s.pc_key_lstick_up,
      &s.pc_key_lstick_down,
      &s.pc_key_lstick_left,
      &s.pc_key_lstick_right,
      &s.pc_key_lstick_press,
      &s.pc_key_rstick_press,
      &s.pc_key_dpad_up,
      &s.pc_key_dpad_down,
      &s.pc_key_dpad_left,
      &s.pc_key_dpad_right,
      &s.pc_key_a,
      &s.pc_key_b,
      &s.pc_key_x,
      &s.pc_key_y,
      &s.pc_key_left_shoulder,
      &s.pc_key_right_shoulder,
      &s.pc_key_left_trigger,
      &s.pc_key_right_trigger,
      &s.pc_key_back,
      &s.pc_key_start,
  };
}
template <class T> bool Parse(const std::string& text, T& value) {
  const char* end=text.data()+text.size();
  const auto result=std::from_chars(text.data(),end,value);
  return !text.empty() && result.ec==std::errc{} && result.ptr==end;
}
struct Session {
  Input& input;
  GameSettings* saved=nullptr;
  Profile current;
  fs::path path;
  std::array<size_t,count> ids{};
  bool ready=false;
  std::string notice;
  explicit Session(Input& in,GameSettings* settings_file=nullptr):input(in),saved(settings_file) {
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
    bool loaded=false;
    if(file) {
      loaded=Read(file,p) && Apply(p,false);
      if(!loaded) notice="Could not load IronMan.controls. Using launch settings.";
      file.close();
    }
    LoadSettings(loaded);
  }
  // IronMan.toml holds what was last saved. A value that differs from
  // IronMan.controls was changed in RecompLauncher, so it wins.
  void LoadSettings(bool loaded) {
    if(!saved) return;
    const Profile base=current;
    Profile p=base;
    bool changed=false;
    float speed=0;
    if(Parse(saved->pc_mouse_speed.Get(),speed) && speed>=0.01f && speed<=100.f && speed!=base.speed) {
      p.speed=speed;
      changed=true;
    }
    const std::string invert=saved->pc_mouse_invert.Get();
    if((invert=="0" || invert=="1") && (invert=="1")!=base.invert) {
      p.invert=invert=="1";
      changed=true;
    }
    const auto settings=KeySettings(*saved);
    for(int i=0;i<count;++i) {
      int key=0;
      // A key already in use swaps, as it does in the game's own page.
      if(Parse(settings[i]->Get(),key) && Allowed(key) && key!=base.keys[i]) {
        p.Assign(i,key);
        changed=true;
      }
    }
    if(changed) (void)Apply(p,true);
    else if(loaded) Sync(current);
  }
  // So that the launcher shows what the game uses.
  void Sync(const Profile& p) {
    if(!saved) return;
    const auto file=REX_PATHS().config_file.Get();
    if(file.empty()) return;
    const auto layer=rex::SettingLayer::kRuntime;
    char text[32];
    const auto end=std::to_chars(text,text+sizeof(text),p.speed).ptr;
    (void)saved->pc_mouse_speed.Set(layer,std::string(text,end));
    (void)saved->pc_mouse_invert.Set(layer,std::string(p.invert?"1":"0"));
    const auto settings=KeySettings(*saved);
    for(int i=0;i<count;++i) (void)settings[i]->Set(layer,std::to_string(p.keys[i]));
    if(auto result=rex::GetSettingsRegistry().Save(file); !result) notice="Could not save IronMan.toml.";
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
    if(save) Sync(p);
    return true;
  }
};
} // namespace ironman::controls
