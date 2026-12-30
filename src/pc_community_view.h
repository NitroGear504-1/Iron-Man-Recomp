// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "pc_menu_request.h"
#include <rex/ui/ui_system.h>
#include <imgui.h>
#if defined(_WIN32)
#include <shellapi.h>
#pragma comment(lib,"shell32.lib")
#endif

namespace ironman::controls::community {
// Draw with the SDK's existing overlay pass. No ImGui windows, navigation
// focus or mouse capture. All input comes through the title's menu listener.
struct Canvas {
  ImDrawList& list;
  float scale, ox, oy;
  Canvas(ImDrawList& l,float w,float h) : list(l),
      scale((std::min)(w/1280.f,h/720.f)), ox((w-1280*scale)*.5f), oy((h-720*scale)*.5f) {}
  ImVec2 At(float x,float y) const { return {ox+x*scale,oy+y*scale}; }
  static constexpr ImU32 gold=IM_COL32(255,182,90,255);
  static constexpr ImU32 white=IM_COL32(255,243,227,255);
  static constexpr ImU32 muted=IM_COL32(220,203,190,255);
  static constexpr ImU32 edge=IM_COL32(202,79,26,215);
  void Line(float x,float y,float u,float v,ImU32 color,float width=1.3f) {
    list.AddLine(At(x,y),At(u,v),color,scale*width);
  }
  void Plate(Rect b,bool selected,bool hover) {
    const float x=b.x, y=b.y, r=x+b.w, end=y+b.h;
    const ImVec2 shape[]={At(x,y),At(r-10,y),At(r,y+10),At(r,end),At(x+8,end),At(x,end-8)};
    const auto fill=hover ? IM_COL32(102,43,16,249) :
                    selected ? IM_COL32(65,25,13,247) : IM_COL32(19,13,12,237);
    list.AddConvexPolyFilled(shape,6,fill);
    list.AddPolyline(shape,6,hover?gold:edge,ImDrawFlags_Closed,1.1f*scale);
    Line(x+9,end,r,end,hover||selected?gold:edge,1.6f);
    Line(x+2,y+1,x+2,y+12,hover?white:gold,3.f);
    if(hover || selected) {
      const auto start=IM_COL32(255,129,35,60), clear=IM_COL32(255,129,35,0);
      list.AddRectFilledMultiColor(At(x+9,end-12),At(r,end),clear,clear,start,start);
    }
  }
  // Original single-stroke capitals. Each pair is one (x,y) on a 7x9
  // grid, spaces lift the pen. Independent of the host's debug font.
  static const char* Glyph(char c) {
    static constexpr const char* letters[]={
      "090220507279 0575", "09006071735404 546577685909", "701001081979",
      "09005072775909", "70000979 0464", "700009 0464", "7010010819797444",
      "0009 0474 7079", "1070 4049 1979", "7077591907", "0009 7006 3479",
      "000979", "090034447079", "09007970", "106071786919080110",
      "09005071735404", "106071786919080110 4479", "09006071736404 3479",
      "70100103146475786909", "0070 4049", "000819697870", "00293970",
      "000934447970", "0079 7009", "00354570 4549", "00700979"
    };
    if(c>='A' && c<='Z') return letters[c-'A'];
    switch(c) {
      case '0': return "106071786919080110 1673";
      case '1': return "13304049 1979";
      case '2': return "01106071736415060979";
      case '3': return "00106071735424 546575786909";
      case '4': return "600676 6069";
      case '5': return "7000046475786909";
      case '.': return "3839";
      case '-': return "1464";
      case '/': return "7009";
      case ',': return "3829";
      default: return "";
    }
  }
  void Text(float x,float y,const char* text,float height,ImU32 color,float width=1.f) {
    const float dx=height*.093f*width, dy=height/9;
    for(;*text;++text) {
      const char* path=Glyph(*text);
      while(*path) {
        ImVec2 pts[16];
        int n=0;
        while(*path && *path!=' ' && n<16) {
          pts[n++]=At(x+(path[0]-'0')*dx,y+(path[1]-'0')*dy);
          path+=2;
        }
        if(n>=2) list.AddPolyline(pts,n,color,0,(std::max)(1.f,scale*height*.119f));
        if(*path==' ') ++path;
      }
      x+=(*text==' '?6.f:10.f)*dx;
    }
  }
  void Tab(Rect b,Item id,const Panel& panel) {
    const bool current=panel.tab==id, hover=panel.hover==id;
    const auto color=current||hover ? gold:white;
    Plate(b,current,hover);
    const float x=b.x+18,y=b.y+21;
    if(id==Item::Support) {
      const ImVec2 heart[]={At(x,y-4),At(x+4,y-8),At(x+8,y-8),At(x+10,y-4),
        At(x+12,y-8),At(x+17,y-8),At(x+20,y-4),At(x+20,y),At(x+10,y+9),At(x,y)};
      list.AddPolyline(heart,10,gold,ImDrawFlags_Closed,1.9f*scale);
      Text(x+33,y-6,"SUPPORT",13,color);
    } else {
      Line(x,y-8,x+7,y-8,gold,2);
      Line(x,y-8,x,y+8,gold,2);
      Line(x,y+8,x+7,y+8,gold,2);
      for(int i=-1;i<=1;++i) Line(x+5,y+4*i,x+(i==1?14:20),y+4*i,gold,1.7f);
      Text(x+33,y-6,"CREDITS",13,color);
    }
    const float r=b.x+b.w-20, k=current?1.f:-1.f;
    Line(r-5,y-2*k,r,y+3*k,color,1.7f);
    Line(r,y+3*k,r+5,y-2*k,color,1.7f);
  }
  void Draw(const Panel& p) {
    Tab(support,Item::Support,p);
    Tab(credits,Item::Credits,p);
    if(p.tab==Item::Support) {
      for(int i=0;i<2;++i) {
        const auto& d=team[i];
        const auto b=i==0 ? first : second;
        const bool hover=p.hover==d.link;
        Plate(b,false,hover);
        Text(b.x+19,b.y+13,d.name,14,white);
        Text(b.x+19,b.y+40,d.address,10.5f,gold);
        float x=b.x+b.w-43,y=b.y+25;
        Line(x,y+16,x+16,y,gold,2);
        Line(x+3,y,x+16,y,gold,2);
        Line(x+16,y,x+16,y+13,gold,2);
      }
      if(p.failed) {
        Plate({first.x,first.y-40,first.w,36},false,false);
        Text(first.x+19,first.y-28,"COULD NOT OPEN BROWSER",11,white);
      }
    } else if(p.tab==Item::Credits) {
      Plate(details,false,false);
      const float x=details.x+19;
      for(int i=0;i<2;++i) {
        const auto& d=team[i];
        const float y=details.y+19+i*192;
        Text(x,y,d.name,15,white);
        Text(x,y+27,d.role,10.5f,gold,.95f);
        if(*d.focus) Text(x,y+46,d.focus,10.5f,gold,.95f);
        const float body=y+(*d.focus?73:56);
        float lineY=body;
        for(const char* line:d.summary) {
          Text(x,lineY,line,11.5f,muted,.87f);
          lineY+=20;
        }
      }
      Line(x,details.y+192,details.x+details.w-19,details.y+192,edge);
    }
  }
};

#if defined(_WIN32)
class View final : public rex::ui::DialogBase {
  rex::ui::IUISystem& ui;
  std::weak_ptr<MenuInput> owner;
  std::shared_ptr<std::atomic<bool>> registered;
  bool firstFrame=true;
 public:
  View(rex::ui::IUISystem& u,std::weak_ptr<MenuInput> m,std::shared_ptr<std::atomic<bool>> flag)
      : ui(u),owner(std::move(m)),registered(std::move(flag)) {}
  ~View() override {
    if(auto m=owner.lock()) m->PaintPanel(false);
    registered->store(false);
  }
  bool Draw(ImGuiIO& io) override {
    auto m=owner.lock();
    if(!m || !m->MainMenu()) return false;
    auto p=m->PaintPanel(ui.IsFocused() && !ui.IsExclusiveInputActive() &&
                         io.DisplaySize.x>0 && io.DisplaySize.y>0);
    if(!p.painted) return true;
    if(firstFrame) {
      firstFrame=false;
      REXLOG_INFO("IronMan: KBM10 main menu panel drawn");
    }
    Canvas(*ImGui::GetBackgroundDrawList(),io.DisplaySize.x,io.DisplaySize.y).Draw(p);
    const auto link=m->TakeLink();
    if(link!=Item::None) {
      // Leave the synchronous render callback before handing the URL to
      // Windows. A hover, key press or click outside a link cannot get here.
      ui.PostTask([weak=owner,link,host=&ui] {
        const auto input=weak.lock();
        if(!input || !input->MainMenu() || !host->IsFocused() ||
           host->IsExclusiveInputActive()) return;
        for(const auto& dev:team) if(dev.link==link) {
          const auto result=::ShellExecuteW(nullptr,L"open",dev.url,nullptr,nullptr,SW_SHOWNORMAL);
          if(reinterpret_cast<std::intptr_t>(result)<=32) input->LinkFailed();
          REXLOG_INFO("IronMan: KBM10 support link {} {}",dev.name,
                      reinterpret_cast<std::intptr_t>(result)>32?"opened":"failed");
        }
      });
    }
    return true;
  }
};
#endif
} // namespace ironman::controls::community
