// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "pc_controls.h"
#include "pc_community.h"
#include "pc_menu_wake.h"
#include "pc_scene.h"
#include <deque>
#include <rex/logging/log_category.h>
#include <rex/ui/ui_event.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>
#include <charconv>

namespace ironman::controls {
using Clock = std::chrono::steady_clock;

// Page changes delimit input. Native menu callbacks can be seconds apart.
struct Event {
  std::string action;
  int x = -1, y = -1;
};
inline Event Point(float x,float y,float w,float h) {
  if (w<=0 || h<=0) return {};
  const float scale=(std::min)(w/1280.f,h/720.f);
  x=(x-w/2)/scale+640;
  y=(y-h/2)/scale+360;
  if (x<0 || y<0 || x>=1280 || y>=720) return {};
  return {"click",int(x),int(y)};
}

struct Editor {
  Profile draft;
  int listening=-1, held=0;
  Clock::time_point pressed{};
  void Stop() { listening=-1; held=0; }
  void Begin(const Profile& profile) { draft=profile; Stop(); }
  void Capture(int i) { if(i>=0 && i<count) { listening=i; held=0; } }
  void Key(int key,bool down,Clock::time_point now) {
    if(listening<0 || !Allowed(key)) return;
    if(down && !held) { held=key; pressed=now; }
    if(!down && held==key) {
      if(key!=27 || now-pressed<std::chrono::milliseconds(650))
        draft.Assign(listening,key);
      Stop();
    }
  }
  void Change(int i,int step) {
    if(i==0) draft.speed=std::clamp(std::round(draft.speed*20+step)/20.f,.05f,5.f);
    if(i==1) draft.invert=!draft.invert;
  }
};

// This listener paints nothing. The title's Settings rows own all visuals.
class MenuInput final : public rex::ui::IUIEventListener {
  Session session;
  std::mutex mutex;
  Editor editor;
  std::string screen;
  std::deque<Event> pending;
  Event down, hover;
  int lastBand=0;
  Clock::time_point hoverTime{}, clickTime{};
  using Item=community::Item;
  community::Panel panel;
  Item requestedLink=Item::None;
  int hot=0;
  bool initialTitle=true, resumeTitle=false;
  bool resample=true, ready=true, titleRequested=false;
  bool missionIntro=false, hubMovie=false, hudSeen=false;
  scene::Clip lastClip=scene::Clip::None;
  int remainingTrace=0;
  Clock::time_point busySince{}, lastMove{}, nextProbe{}, briefingClosed{}, traceEnd{};
  float lastX=-1, lastY=-1;
  // Where the mouse was when it last really moved, and when that was. A mouse that
  // lies still must not move the rows of someone who uses a controller or the keys.
  float restX=-1, restY=-1;
  Clock::time_point movedAt{};
  unsigned lastWidth=0, lastHeight=0;
  Clock::time_point sceneEnd{};
  void InvalidatePointer() {
    resample=true;
    lastBand=0;
    hot=0;
    panel.hover=Item::None;
  }
  bool Movie() const { return screen=="intro" || screen=="movie"; }
  void EndScene() {
    if(!Movie()) return;
    ClearClicks();
    screen.clear();
    rootOpen=false;
    resumeTitle=false;
    missionIntro=hubMovie=false;
    scene::Watch(false);
  }
  void BeginScene(bool hub,bool mission) {
    if(!Movie()) resumeTitle=screen=="native" && rootOpen && initialTitle;
    ClearClicks();
    rootOpen=false;
    screen="movie";
    hubMovie=hub;
    missionIntro=mission;
    briefingClosed={};
    sceneEnd=Clock::now()+std::chrono::minutes(3);
    scene::Watch(missionIntro && hudSeen);
  }
  // Called under the input lock, including at paint and link dispatch.
  // Never let a parent menu poll resurrect links under a playing movie.
  void SyncScene() {
    const auto clip=scene::Playing();
    if(clip!=lastClip) {
      lastClip=clip;
      if(clip==scene::Clip::Hub && (screen=="main" || screen=="archive" ||
          screen=="native" || screen=="front" || screen.empty() || Movie())) {
        BeginScene(true,false);
        REXLOG_INFO("IronMan: KBM11 hub movie input, tabs closed");
      } else if(clip==scene::Clip::Intro && (screen.empty() || Movie() ||
                screen=="mission" || screen=="missionDialog")) {
        BeginScene(false,true);
        REXLOG_INFO("IronMan: KBM11 level movie input");
      } else if(clip==scene::Clip::None && (missionIntro || hubMovie)) {
        // Discard an in-flight press before the next screen can read it.
        ClearClicks();
        scene::Watch(missionIntro && hudSeen);
      }
    }
    if(!Movie()) return;
    if(missionIntro && hudSeen && scene::Ready()) {
      REXLOG_INFO("IronMan: KBM11 gameplay camera active, releasing movie input");
      traceEnd=Clock::now()+std::chrono::seconds(25);
      remainingTrace=3;
      EndScene();
    } else if(Clock::now()>=sceneEnd && clip==scene::Clip::None) {
      REXLOG_INFO("IronMan: KBM11 movie input expired");
      EndScene();
    }
  }
  // The tabs stay in view while a native animation holds the menu's input,
  // which is after every step in it. They only take clicks when it is over.
  bool TabsVisible() const {
    return screen=="main" && scene::Playing()==scene::Clip::None;
  }
  bool ShowTabs() const { return TabsVisible() && ready; }
  void DropHover() {
    hover={};
    lastBand=0;
    if(pending.empty()) {
      if(Editing() && !refresh) WakeEditor(false);
      WakePointer(false);
    }
  }
  float wheel=0;
  int confirmKey=32;
  bool rootOpen=false;
  bool suppressed[256]{};
  bool refresh=false, failed=false;
  unsigned finger=rex::ui::TouchEvent::kPointerIDNone;
  bool Editing() const { return screen=="frontKeys" || screen=="pauseKeys"; }
  void ClearClicks() {
    panel={};
    requestedLink=Item::None;
    InvalidatePointer();
    ready=true;
    lastMove={};
    nextProbe={};
    lastPointerPoll.store(0);
    WakePointer(false);
    DropHover();
    menuWheel.Clear();
    WakeEditor(false);
    down={}; pending.clear(); wheel=0; finger=rex::ui::TouchEvent::kPointerIDNone;
  }
  void Queue(Event event) {
    if(event.action.empty() || pending.size()>=64) return;
    if(Editing() && editor.listening>=0 && event.action!="back") return;
    pending.push_back(std::move(event));
    if(Editing() && pending.size()==1) WakeEditor(true);
  }
  // Shared A/B routing. Coordinates are in the title's 1280x720 space.
  // Only one layout owns a click. In particular, X / Reset sits between
  // A and B on settings pages, and the underlying footer is inert in dialogs.
  enum class Prompt { None, Accept, Back, Reset, Start, Skip };
  bool Modal() const {
    return screen=="frontExit" || screen=="frontPopup" || screen=="returnDialog" || screen=="exitDialog" || screen=="popup" || screen=="missionDialog";
  }
  Prompt Hit(const Event& pos) const {
    const int x=pos.x, y=pos.y;
    if(pos.action.empty()) return Prompt::None;
    if(Movie()) return Prompt::Skip;
    if(screen=="native" && rootOpen && initialTitle) {
      // The title screen precedes the first main menu poll. The label
      // sits at the bottom center of the 1280 x 720 reference frame.
      if(x>=350 && x<=930 && y>=530 && y<=635) return Prompt::Start;
      if(y<635) return Prompt::Skip;
    }
    // The front-end dialog is centered. The pause dialog uses a
    // left-aligned footer. Never try the other layout on a miss.
    if(screen=="frontExit" || screen=="frontPopup") {
      if(y<414 || y>464) return Prompt::None;
      if(x>=496 && x<=618) return Prompt::Accept;
      if(x>=649 && x<=790) return Prompt::Back;
      return Prompt::None;
    }
    if(Modal()) {
      if(y<470 || y>510) return Prompt::None;
      if(x>=302 && x<=(screen=="exitDialog"?391:382)) return Prompt::Accept;
      if(x>=(screen=="exitDialog"?408:396) && x<=(screen=="exitDialog"?488:529))
        return Prompt::Back;
      return Prompt::None;
    }
    if(screen=="mission") {
      if(y>=600 && y<=646) {
        if(x>=665 && x<=811) return Prompt::Accept;
        if(x>=831 && x<=939) return Prompt::Back;
      }
      return Prompt::None;
    }
    const bool pause=screen=="pause" || screen=="pauseList" ||
        screen=="pauseRows" || screen=="pauseKeys" || screen=="pauseMap" || screen=="pauseMapBack";
    const bool settings=Editing() || screen=="rows" || screen=="pauseRows";
    if(std::abs(y-(pause?590:658))>23) return Prompt::None;
    const int offset=x-(pause?147:76);
    if(screen=="controllerBack" || screen=="pauseMapBack")
      return offset>=0 && offset<151 ? Prompt::Back : Prompt::None;
    if(offset>=0 && offset<141) return Prompt::Accept;
    if(settings) {
      if(offset>=141 && offset<405) return Prompt::Reset;
      if(offset>=405 && offset<550) return Prompt::Back;
    } else if(offset>=149 && offset<280 && screen!="main") {
      return Prompt::Back;
    }
    return Prompt::None;
  }
  // Bucket movement by visible row, never by mouse polling rate. The Lua
  // handler resolves the actual item, active flags and scrolled list offset.
  int Band(const Event& p) const {
    const int x=p.x,y=p.y;
    if(screen=="pause")
      return x>=160 && x<=632 && y>=164 && y<404 ? 1+(y-164)/48 : 0;
    if(screen=="pauseList" || screen=="pauseRows" || screen=="pauseKeys")
      return x>=153 && x<=1150 && y>=212 && y<548 ? 1+(y-212)/48 : 0;
    if(screen=="rows" || screen=="frontKeys")
      return x>=210 && x<=1050 && y>=290 && y<626 ? 1+(y-290)/48 : 0;
    if(screen=="main" || screen=="settings" || screen=="front" || screen=="native") {
      const int left=(screen=="settings" || screen=="front")?500:127;
      // The selected tab stays at y=304. Settings can have eight tabs.
      const int radius=screen=="settings"?7:6;
      const int first=304-19-38*radius;
      if(x>=left && x<=left+333 && y>=first && y<304+19+38*radius) return 1+(y-first)/38;
    }
    return 0;
  }
  Item PanelHit(const Event& p) const {
    return ShowTabs() ? panel.Hit(p.x,p.y) : Item::None;
  }
  void Motion(float x,float y,Clock::time_point now) {
    const auto size=session.input.GetPointer();
    if(!size.window_width || !size.window_height) return;
    if(restX<0) { restX=x; restY=y; }
    if(std::abs(x-restX)+std::abs(y-restY)>=4) { restX=x; restY=y; movedAt=now; }
    const bool moved=lastX!=x || lastY!=y || lastWidth!=size.window_width ||
                     lastHeight!=size.window_height;
    if(moved || resample) {
      if(moved || !lastWidth || lastMove==Clock::time_point{}) lastMove=now;
      lastX=x; lastY=y;
      lastWidth=size.window_width; lastHeight=size.window_height;
    }
    // A hover is only a preview. Retry a lost wake from a fresh sample,
    // never a stored click. Cap retries if a page has no input handler.
    const bool recent=now-lastMove<std::chrono::milliseconds(1500);
    const bool retry=recent && !hover.action.empty() &&
                     now-hoverTime>=std::chrono::milliseconds(210);
    const bool probe=recent && !ready && now>=nextProbe;
    if(!moved && !resample && !retry && !probe) return;
    resample=false;
    const auto pos=Point(x,y,float(lastWidth),float(lastHeight));
    const int band=Band(pos);
    const bool capture=Editing() && editor.listening>=0;
    const auto prompt=Hit(pos);
    panel.hover=PanelHit(pos);
    // Distinct targets let the cursor pulse once on crossing a row boundary.
    hot=0;
    if(ready && !capture) {
      if(panel.hover!=Item::None) hot=64+int(panel.hover);
      else if(prompt!=Prompt::None && prompt!=Prompt::Skip) hot=32+int(prompt);
      else if(band && (screen=="rows" || screen=="pauseRows" ||
                       (Editing() && band<=2))) {
        // Stepping across a settings row can enter a different arrow.
        const bool paused=screen=="pauseRows" || screen=="pauseKeys";
        const int left=paused ? 789 : 686, right=paused ? 1150 : 1050;
        const int side=pos.x>=left-26 && pos.x<left+40 ? 1 : pos.x>=right-54 ? 2 : 0;
        hot=100+band*3+side;
      } else hot=band;
    }
    if(Movie() || capture || !down.action.empty() ||
       finger!=rex::ui::TouchEvent::kPointerIDNone) return;
    if(now-movedAt>std::chrono::milliseconds(1500)) {
      lastBand=band;
      return;
    }
    if(!pending.empty() || refresh || menuWheel.Active()) {
      // Keep motion that came after an action until its final release.
      // A stationary pointer must not undo keyboard or wheel navigation.
      InvalidatePointer();
      return;
    }
    if(!ready) {
      // An animation can finish without another pad callback. Ask the
      // native handler to check allowInput again, even with a still mouse.
      if(band && recent && now>=nextProbe && !Editing() && !Modal()) {
        nextProbe=now+std::chrono::milliseconds(230);
        WakePointer(true);
      }
      return;
    }
    if(screen=="native" && rootOpen && initialTitle) {
      if(titleRequested && band && now>=nextProbe) {
        nextProbe=now+std::chrono::milliseconds(230);
        WakePointer(true);
      }
      return;
    }
    if(band==lastBand && !retry) return;
    lastBand=band;
    // A leave only needs to clear a temporary preview on fixed-bar menus.
    if(!band && screen!="main" && screen!="settings" && screen!="front") {
      hover={};
      if(Editing() && !refresh) WakeEditor(false);
      else WakePointer(false);
      return;
    }
    hover={band?"hover":"leave",pos.x,pos.y};
    hoverTime=now;
    if(Editing()) WakeEditor(true);
    else if(screen!="native" || !initialTitle) WakePointer(true);
  }
  bool ClosePanel() {
    if(screen!="main" || panel.tab==Item::None) return false;
    panel.Toggle(Item::None);
    requestedLink=Item::None;
    InvalidatePointer();
    return true;
  }
  void Back() {
    if(ClosePanel()) return;
    if(Editing()) Queue({"back"});
    else menuWheel.Prompt(false);
  }
  void Click(Event position) {
    const auto item=PanelHit(position);
    if(item!=Item::None || PanelHit(down)!=Item::None) {
      if(item==Item::None || item!=PanelHit(down)) return;
      if(item==Item::Support || item==Item::Credits) {
        panel.Toggle(item);
        // The link hit boxes only become active after the view has
        // drawn the expanded section. Ignore a second tap before then.
        panel.painted=false;
        requestedLink=Item::None;
        REXLOG_INFO("IronMan: KBM10 panel {}",int(panel.tab));
      } else {
        requestedLink=item;
      }
      resample=true;
      return;
    }
    const auto button=Hit(position);
    if(button!=Hit(down)) return;
    if(button==Prompt::Start || button==Prompt::Skip) {
      ClearClicks();
      if(button==Prompt::Start) titleRequested=true;
      if(missionIntro || hubMovie) menuWheel.SkipIntro();
      else if(button==Prompt::Start || screen=="intro") menuWheel.Start();
      else menuWheel.Prompt(true);
      REXLOG_INFO("IronMan: KBM09 {} {} click {} {}",screen,button==Prompt::Start?"start":"skip",position.x,position.y);
      return;
    }
    if(!Editing())
      REXLOG_INFO("IronMan: KBM09 pointer {} {} {} {}",screen,position.x,position.y,
                  button==Prompt::Accept?"A":button==Prompt::Back?"B":button==Prompt::Reset?"X":"other");
    if(button!=Prompt::None) {
      if(button==Prompt::Back) Back();
      else if(button==Prompt::Reset) {
        clickTime=Clock::now();
        Queue({"reset"});
        if(!Editing()) WakePointer(true);
      }
      else if(Editing()) Queue({"save"});
      else menuWheel.Prompt(true);
      return;
    }
    if(Modal() || screen=="mission" || screen=="archive") return;
    const int band=Band(position);
    if(!band || Band(down)!=band) return;
    if(!Editing()) {
      pending.clear();
      clickTime=Clock::now();
    }
    Queue(position);
    if(!Editing() && screen!="native") WakePointer(true);
  }
  void Pointer(bool press,float x,float y) {
    auto size=session.input.GetPointer();
    auto position=Point(x,y,float(size.window_width),float(size.window_height));
    if(press) {
      DropHover();
      down=position;
      return;
    }
    if(!down.action.empty() && !position.action.empty()) {
      if(Movie() || (std::abs(position.x-down.x)<16 && std::abs(position.y-down.y)<16))
        Click(position);
      else if(Editing() && std::abs(position.y-down.y)>48 &&
              std::abs(position.y-down.y)>std::abs(position.x-down.x))
        Queue({position.y<down.y?"next":"prev"});
    }
    down={};
  }
 public:
  explicit MenuInput(Input& input):session(input) {}
  // Input events supply low-latency motion. A sample also handles the
  // stationary cursor when a page opens or its animation unlocks input.
  void SamplePointer(float x,float y) {
    std::lock_guard lock(mutex);
    if(!screen.empty()) Motion(x,y,Clock::now());
  }
  // UI drawing takes a snapshot. No drawing or shell calls under the input lock.
  bool MainMenu() {
    std::lock_guard lock(mutex);
    SyncScene();
    return TabsVisible();
  }
  community::Panel PaintPanel(bool visible) {
    std::lock_guard lock(mutex);
    SyncScene();
    const bool paint=visible && TabsVisible();
    if(panel.painted!=paint) InvalidatePointer();
    if(!paint) { panel={}; requestedLink=Item::None; }
    panel.painted=paint;
    return panel;
  }
  Item TakeLink() {
    std::lock_guard lock(mutex);
    const auto item=std::exchange(requestedLink,Item::None);
    if(!ShowTabs() || !panel.painted || panel.tab!=Item::Support) return Item::None;
    return item;
  }
  void LinkFailed() {
    std::lock_guard lock(mutex);
    if(screen=="main" && panel.tab==Item::Support) panel.failed=true;
  }
  int Hot() {
    std::lock_guard lock(mutex);
    return hot;
  }
  bool Active() {
    std::lock_guard lock(mutex);
    SyncScene();
    return !screen.empty();
  }
  void OnUIEvent(const rex::ui::UIEvent& event) override {
    using Touch=rex::ui::TouchEvent;
    std::lock_guard lock(mutex);
    if(event.GetType()==rex::ui::UIEvent::Type::kFocus) {
      ClearClicks(); editor.Stop(); refresh=Editing();
      std::fill_n(suppressed,256,false);
      return;
    }
    auto* e=event.As<Touch>();
    SyncScene();
    if(!e || screen.empty()) return;
    if(e->GetAction()==Touch::Action::kDown && finger==Touch::kPointerIDNone) {
      finger=e->GetPointerID();
      Pointer(true,e->GetX(),e->GetY());
    } else if(finger==e->GetPointerID() && e->GetAction()!=Touch::Action::kMove) {
      if(e->GetAction()==Touch::Action::kUp) Pointer(false,e->GetX(),e->GetY());
      down={}; finger=Touch::kPointerIDNone;
    }
  }
  void OnInputEvent(rex::InputEvent& e) override {
    using Type=rex::InputEvent::Type;
    std::lock_guard lock(mutex);
    const auto now=Clock::now();
    const int vk=int(e.key);
    const bool release=e.type==Type::kKeyUp;
    if(release && vk>0 && vk<256 && suppressed[vk]) {
      suppressed[vk]=false;
      e.handled=true;
      if(Editing() && editor.held==vk) {
        editor.Key(vk,false,now); refresh=true; WakeEditor(true);
      }
      return;
    }
    if(e.handled) return;
    SyncScene();
    if(screen.empty()) {
      // Trace only the first few clicks after handoff. Never consume a
      // gameplay click or inject Start when the HUD owns input.
      if(remainingTrace && now<traceEnd && e.type==Type::kButtonDown &&
         e.button==rex::MouseButton::kLeft) {
        --remainingTrace;
        REXLOG_INFO("IronMan: KBM09 post-handoff click passed to gameplay");
      }
      return;
    }
    if(e.type==Type::kMotion) { Motion(e.x,e.y,now); return; }
    if(e.type==Type::kKeyDown && vk==27 && !e.repeat && ClosePanel()) {
      suppressed[vk]=true;
      e.handled=true;
      return;
    }
    if(Movie() && (e.button!=rex::MouseButton::kLeft ||
       (e.type!=Type::kButtonDown && e.type!=Type::kButtonUp))) return;
    if(e.type==Type::kButtonDown || e.type==Type::kKeyDown || e.type==Type::kWheel) {
      DropHover();
      if(!Editing()) { pending.clear(); WakePointer(false); }
      if(e.type!=Type::kWheel) menuWheel.Clear();
    }
    if(e.type==Type::kButtonDown || e.type==Type::kButtonUp) {
      const bool press=e.type==Type::kButtonDown;
      if(e.button==rex::MouseButton::kRight) {
        if(press) Back();
      } else if(e.button==rex::MouseButton::kLeft) {
        Pointer(press,e.x,e.y);
      } else return;
      // ReXGlue forwards mouse-down to the title even when handled is
      // true. Its button gate checks kNone. Always let physical releases
      // through so a trigger held before pause can return to neutral.
      if(press) e.button=rex::MouseButton::kNone;
      e.handled=true;
    } else if(e.type==Type::kWheel && e.scroll_y!=0) {
      // ReXGlue reports detents, including fractions on smooth wheels.
      wheel+=std::clamp(e.scroll_y,-23.f,23.f);
      const int steps=int(wheel);
      wheel-=steps;
      if(steps && Editing()) Queue({"wheel "+std::to_string(-steps)});
      else if(steps && !Modal()) menuWheel.Add(steps);
      e.handled=true;
    } else if(Editing() && e.type==Type::kKeyDown && Allowed(vk)) {
      suppressed[vk]=true;
      e.handled=true;
      if(editor.listening>=0) {
        if(!e.repeat) editor.Key(vk,true,now);
        return;
      }
      // Keep using the saved A key until Apply succeeds. A newly assigned
      // key is still a draft, and a capture always takes precedence.
      if(vk==confirmKey) {
        if(!e.repeat) Queue({"save"});
        return;
      }
      if(e.repeat && (vk<37 || vk>40) && vk!='W' && vk!='S') return;
      switch(vk) {
        case 'W': case 38: Queue({"up"}); break;
        case 'S': case 40: Queue({"down"}); break;
        case 37: Queue({"left"}); break;
        case 39: Queue({"right"}); break;
        case 36: Queue({"home"}); break;
        case 35: Queue({"end"}); break;
        case 33: Queue({"prev"}); break;
        case 34: Queue({"next"}); break;
        case 9: Queue({"save"}); break;
        case 'X': Queue({"reset"}); break;
        case 27: Queue({"back"}); break;
      }
    }
  }
  std::string Poll(std::string_view kind,bool interactive=true) {
    std::lock_guard lock(mutex);
    SyncScene();
    if(hubMovie) {
      if(lastClip==scene::Clip::Hub && kind!="mission" && kind!="missionDialog" &&
         kind!="pause") return "";
      EndScene();
    }
    // Evolution's last pad callback can arrive after LaunchLevel.
    if(missionIntro) {
      if(kind!="pause") return "";
      EndScene();
    }
    const bool initial=screen=="native";
    if(kind!=screen) {
      // A parent can also see the event that opened the editor.
      if(Editing() || kind=="frontKeys" || kind=="pauseKeys") return "";
      if(!initial || kind=="popup" || kind=="frontPopup" || kind=="frontExit" ||
         kind=="exitDialog" || kind=="returnDialog") ClearClicks();
      if(initial) { menuWheel.Clear(); down={}; }
      if(kind=="main" || kind=="settings") initialTitle=false;
      screen=kind;
      InvalidatePointer();
    }
    if(ready!=interactive) {
      REXLOG_INFO("IronMan: KBM09 {} input {}",screen,interactive?"ready":"busy");
      ready=interactive;
      if(!ready) busySince=lastMove=Clock::now();
      InvalidatePointer();
    }
    // The native menu can come back from a page with its input still off.
    // No animation of it takes this long, so nothing would turn it on again.
    if(!ready && (screen=="main" || screen=="settings") &&
       Clock::now()-busySince>std::chrono::milliseconds(700)) {
      ready=true;
      InvalidatePointer();
      return "stuck";
    }
    if(!ready) {
      panel.tab=Item::None;
      requestedLink=Item::None;
      lastPointerPoll.store(MenuMillis());
      DropHover();
      pending.clear();
      down={};
      WakePointer(false);
      return "";
    }
    Event event;
    if(!pending.empty()) {
      event=std::move(pending.front());
      pending.pop_front();
      if(!Editing() && Clock::now()-clickTime>std::chrono::milliseconds(350)) event={};
    }
    if(!hover.action.empty() && event.action.empty() && !refresh) {
      const bool expired=Clock::now()-hoverTime>=std::chrono::milliseconds(250);
      if(!expired && (Editing() || initial || pointerWake.load())) event=hover;
      else if(expired && Clock::now()-lastMove<std::chrono::milliseconds(1500))
        InvalidatePointer();
      else lastBand=0; // A physical pad edge won. Allow the next movement in this row.
    }
    hover={};
    WakePointer(false);
    lastPointerPoll.store(MenuMillis());
    if(Editing()) WakeEditor(!pending.empty());
    if(Editing() && editor.listening>=0) {
      if(event.action!="back") return "listening";
      editor.Stop(); refresh=true; event={};
    }
    if(event.action.empty()) {
      if(Editing() && std::exchange(refresh,false)) return "refresh";
      return "";
    }
    if(event.action=="click" || event.action=="hover")
      return event.action+" "+std::to_string(event.x)+" "+std::to_string(event.y);
    return event.action;
  }
  std::string Edit(std::string_view action,int n) {
    std::unique_lock lock(mutex);
    SyncScene();
    if(action=="root" || action=="pause" || action=="loadMenu" ||
       ((action=="mission" || action=="briefing") && lastClip==scene::Clip::Hub)) {
      scene::Retire(lastClip);
      lastClip=scene::Clip::None;
    }
    if(action=="intro" && screen.empty() && initialTitle) {
      ClearClicks();
      screen="intro";
      sceneEnd=Clock::now()+std::chrono::seconds(90);
      REXLOG_INFO("IronMan: KBM09 startup mouse active");
      return "1";
    }
    if(screen=="intro") {
      // Only the early logos own this path. A normal menu, level or HUD
      // takes it away even if no dedicated movie UI was created.
      if(action=="loading" || action=="loadMenu" || action=="movieEnd") return "1";
      if(action=="root" || action=="open" || action=="level" || action=="hud" ||
         action=="mission" || action=="movie" || action=="pause") EndScene();
    }
    const auto now=Clock::now();
    const bool briefing=screen=="mission" || screen=="missionDialog";
    if(action=="loadMenu" || action=="root" || (action=="loading" && !missionIntro))
      hudSeen=false;
    if(action=="loading" || action=="level" || action=="loadMenu" ||
       action=="hud" || action=="movieEnd" || action=="play")
      REXLOG_INFO("IronMan: KBM09 transition {} from {} missionIntro={}",action,
                  screen.empty()?"gameplay":screen.c_str(),missionIntro);
    if(hubMovie && (action=="close" || action=="play" || action=="movie" ||
                    (action=="movieEnd" && lastClip==scene::Clip::Hub))) return "1";
    if(hubMovie && (action=="mission" || action=="briefing" || action=="pause" ||
                    action=="root" || action=="open" || action=="loading")) EndScene();
    if(action=="hud" && (missionIntro || briefing)) {
      // The First Flight HUD is constructed before its intro video.
      // Retain mouse ownership until the player camera actually updates.
      if(!missionIntro) BeginScene(false,true);
      if(!hudSeen) {
        hudSeen=true;
        ClearClicks();
        scene::Watch(true);
        sceneEnd=now+std::chrono::seconds(90);
        REXLOG_INFO("IronMan: KBM11 HUD created, waiting for player camera");
      }
      return "1";
    }
    if(action=="hud" || action=="movieEnd") {
      if(missionIntro && action=="movieEnd") {
        ClearClicks();
        scene::Watch(hudSeen);
        return "1";
      }
      const bool title=resumeTitle && action=="movieEnd" && screen=="movie";
      EndScene();
      if(action=="hud") {
        briefingClosed={};
        hudSeen=true;
      }
      if(title) { rootOpen=true; screen="native"; }
      return "1";
    }
    // A closing briefing and LaunchLevel may be delivered in either order.
    if((action=="close" || action=="play") && briefing) briefingClosed=now;
    if(action=="root" || action=="pause" || action=="mission" || action=="loadMenu" || action=="open")
      briefingClosed={};
    const bool fromBriefing=briefing || (screen.empty() && briefingClosed!=Clock::time_point{} &&
        now-briefingClosed<std::chrono::seconds(10));
    if(missionIntro && (action=="close" || action=="loading" || action=="level" ||
                        action=="play" || action=="mission" || action=="briefing")) {
      if(action=="level") {
        sceneEnd=now+std::chrono::seconds(90);
        scene::Watch(hudSeen);
      }
      return "1";
    }
    if(action=="movie" || ((action=="loading" || action=="level") && fromBriefing)) {
      const bool hub=screen=="main" || screen=="archive" || screen=="front";
      if(!hub && !screen.empty() && screen!="movie" && screen!="native" && !briefing)
        return "0";
      BeginScene(hub,missionIntro || fromBriefing);
      REXLOG_INFO("IronMan: KBM11 movie input {} button={}",action,
                  (hubMovie || missionIntro)?"Start":"A");
      return "1";
    }
    if(action=="loading" || action=="level" || action=="loadMenu") {
      if(screen=="movie" && action=="loading") return "1";
      EndScene();
      action="close";
    }
    if(screen=="movie" && (action=="root" || action=="open" || action=="pause" || action=="mission")) EndScene();
    if(action=="reflow") {
      // The menu has just turned its input on. It may not poll until the next button.
      if(screen=="main" || screen=="settings") ready=true;
      // Only refresh a hover after native layout changes if the mouse
      // was the last input. Leave controller and wheel navigation alone.
      if(!Editing() && !Modal() && !Movie() && (lastBand || !ready)) {
        InvalidatePointer();
        nextProbe={};
        lastMove=now;
      }
      return "1";
    }
    if(action=="settingsReady" || action=="leaveArchive") {
      // MenuSystem changes pages before their first CheckInput. The old
      // layout may have no rows under the pointer (e.g. Controller Map).
      if(screen=="main" || screen=="settings" || screen=="front" || screen=="rows" ||
         screen=="archive" || screen=="controllerBack" || screen=="controller" ||
         (screen=="native" && rootOpen && (!initialTitle || titleRequested))) {
        const char* next=action=="settingsReady"?"settings":"main";
        if(screen!=next) {
          ClearClicks();
          screen=next;
          initialTitle=false;
          REXLOG_INFO("IronMan: KBM09 layout entry {}",screen);
        }
      }
      return "1";
    }
    if(action=="archive" || action=="archiveDisplay") {
      // Display events can arrive while assets are being initialized.
      // Only a live front-end menu can transfer ownership to the archive.
      if(screen=="main" || screen=="front" || screen=="native") {
        ClearClicks();
        screen="archive";
        REXLOG_INFO("IronMan: KBM09 archive opened via {}",action);
      }
    } else if(action=="frontExit" || action=="exitDialog" || action=="returnDialog") {
      ClearClicks();
      screen=action;
    } else if(action=="pause" || action=="mission" || action=="briefing") {
      const auto page=action=="pause"?"pause":"mission";
      if(!Editing() && screen!=page) {
        ClearClicks();
        screen=page;
      }
      if(action!="briefing") rootOpen=true;
    } else if(action=="root" || action=="open") {
      if(action=="root") rootOpen=true;
      if(screen.empty()) { InvalidatePointer(); screen="native"; }
    } else if(action=="close" || action=="play") {
      if(action=="play" && (Editing() || rootOpen)) return "0";
      rootOpen=false;
      editor.Stop(); ClearClicks(); screen.clear(); refresh=false;
    } else if(action=="start") {
      screen=n==1?"pauseKeys":"frontKeys";
      confirmKey=session.current.keys[10]; // A / Select
      editor.Begin(session.current); failed=false; refresh=false; ClearClicks();
    } else if(action=="save") {
      const auto profile=editor.draft;
      lock.unlock();
      const bool ok=session.Apply(profile,true);
      lock.lock();
      failed=!ok;
      if(!ok) return "0";
    } else if(action=="defaults") {
      editor.Begin(Profile{}); failed=false;
    } else if(action=="listen") {
      ClearClicks(); editor.Capture(n-2);
    } else if(action=="less" || action=="more") {
      editor.Change(n,action=="more"?1:-1);
    } else if(action=="value") {
      if(n==0) return std::to_string(int(std::lround(100*editor.draft.speed)))+"%";
      if(n==1) return editor.draft.invert?"ON":"OFF";
      if(n==count+2) return failed?"SAVE FAILED":"APPLY";
      if(n<2 || n>=count+2) return "";
      if(editor.listening==n-2) return "PRESS KEY";
      const auto key=static_cast<rex::VirtualKey>(editor.draft.keys[n-2]);
      lock.unlock();
      return session.input.VirtualKeyToString(key);
    }
    if(action=="save" || action=="cancel") {
      editor.Stop(); ClearClicks(); refresh=false; screen=screen=="pauseKeys"?"pauseList":"settings";
    }
    return "1";
  }
};
inline std::atomic<std::weak_ptr<MenuInput>> menu_input;
inline int Number(std::string_view text) {
  int n=-1;
  if(text.empty()) return -1;
  const auto r=std::from_chars(text.data(),text.data()+text.size(),n);
  return r.ec==std::errc{} && r.ptr==text.data()+text.size()?n:-1;
}
} // namespace ironman::controls
