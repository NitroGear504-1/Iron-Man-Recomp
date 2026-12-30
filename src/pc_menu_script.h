// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>
#include <string_view>
#include <array>
#include <utility>

namespace ironman::controls {

// Run on the menu's own input tick. Positions are in the title's 1280 x 720
// reference frame. The SDK listener supplies clicks, never OS key injection.
inline constexpr std::string_view kMenuInput = R"lua(
local function PC04_edit(action)
  return stringTable.lookup("pcvideo:edit " .. action)
end

local function PC04_keys(self, slots, action, hit)
  local first = self.pcKeyFirst or 0
  local index = self.pcKeyIndex or 0
  local repaint = self.pcKeyFirst == nil or action == "refresh"
  if self.pcKeyFirst == nil then index = 0 end
  if action == "back" then
    PC04_edit("cancel")
    self.pcKeyFirst = nil
    self.pcKeyPage = nil
    _G.director.self.sidecarMgr.self.flow:_FlowBack()
    return
  end
  if hit and hit >= 1 and hit <= slots then index = first + hit - 1 end
  if action == "up" then index = (index + 22) % 23 end
  if action == "down" then index = (index + 1) % 23 end
  -- Move the list on the first wheel detent. Keep the highlighted row
  -- under the same position until the last page, then reach its end.
  if string.sub(action,1,6) == "wheel " then
    local step = tonumber(string.sub(action,7)) or 0
    first = math.max(0, math.min(23 - slots, first + step))
    index = math.max(first, math.min(first + slots - 1, index + step))
  end
  if action == "home" then index = 0 end
  if action == "end" then index = 22 end
  if action == "prev" then index = math.max(0, index - slots) end
  if action == "next" then index = math.min(22, index + slots) end
  if action == "reset" then PC04_edit("defaults") repaint = true end
  if action == "save" or (action == "choose" and index == 22) then
    if PC04_edit("save") == "1" then
      self.pcKeyFirst = nil
      self.pcKeyPage = nil
      _G.director.self.sidecarMgr.self.flow:_FlowBack()
      return
    end
    index = 22
    repaint = true
  elseif action == "choose" and hit and index >= 2 then
    PC04_edit("listen " .. index)
    repaint = true
  elseif index < 2 and (action == "left" or action == "right" or (hit and action == "choose")) then
    PC04_edit((action == "left" and "less " or "more ") .. index)
    repaint = true
  end
  first = math.max(0, math.min(first, index))
  if index >= first + slots then first = index - slots + 1 end
  if repaint or first ~= self.pcKeyFirst then
    for i = 1, slots do
      local k = first + i - 1
      local label = "sPC_BIND" .. k
      local key = "PC/Key" .. k
      local item = self["menuItem" .. i .. "Child"]
      if i > 5 then
        self.pcNames[i] = stringTable.lookup(label)
        item.properties.ButtonName = self.pcNames[i]
      else
        self.__entity.properties["ButtonName" .. i] = label
        item.properties.ButtonName = self.__entity.properties["ButtonName" .. i]
      end
      if slots == 4 and self.pcList then self.pcList[i] = {label, key} end
      item:SetSettingsWidget(key)
      local toggle = item.self.inputEntity
      if toggle and toggle.self.toggleTextChild then
        toggle.self.toggleTextChild.properties.String = PC04_edit("value " .. k)
      end
    end
  end
  if first ~= self.pcKeyFirst or index ~= self.pcKeyIndex then
    self:SetMenuItem(index - first + 1)
  end
  self.pcKeyFirst = first
  self.pcKeyIndex = index
end

-- Front-end tabs move behind a fixed selection bar. Preview the tab in
-- place, otherwise the list scrolls itself away from the pointer. Restore
-- the tab before any native navigation, animation or page transition.
local function PC06_unmark(self)
  local tab = self.pcHoverTab
  if tab then
    local p = tab.properties.Position
    if p and p.x == self.pcHoverX + 12 then
      tab.properties.Position = vector2.new(self.pcHoverX, p.y)
    end
    self.pcHoverTab = nil
  end
end

local function PC06_mark(self, tab)
  -- A native animation can rewrite Position without changing the tab.
  if tab and tab == self.pcHoverTab then
    local p = tab.properties.Position
    if p and p.x == self.pcHoverX + 12 and p.y == self.pcHoverY then return end
  end
  PC06_unmark(self)
  if not tab or not tab.properties or not vector2 then return end
  local p = tab.properties.Position
  if not p then return end
  self.pcHoverX, self.pcHoverY = p.x, p.y
  self.pcHoverTab = tab
  tab.properties.Position = vector2.new(p.x + 12, p.y)
end

-- Prefer the same focus routine as the D-pad. A State of zero can
-- leave the previous highlight drawn, even when the property reads zero.
local function PC07_pause(self, i, item)
  local old = self.currentSelection
  if old == i then return end
  local focus = self.pcFocusMethod and self[self.pcFocusMethod]
  if focus and pcall then
    local ok = pcall(focus, self, i)
    if ok and self.currentSelection == i then
      PC06_unmark(self)
      return
    end
  end
  local previous = old and self.__entity:findChild("menuItem" .. old)
  local changed = false
  if previous and pcall then
    changed = pcall(function()
      if not self.pcFocusOn then
        local active, idle = previous.properties.State, item.properties.State
        self.pcFocusOn = active and active ~= 0 and active ~= idle and active or 1
        local nativeIdle = idle ~= self.pcFocusOn and idle ~= 0 and idle
        self.pcFocusOff = nativeIdle or self.pcFadeState or (self.pcFocusOn == 2 and 1 or 2)
        stringTable.lookup("pcvideo:note KBM09 pause states " .. tostring(active) ..
          "/" .. tostring(idle) .. " clear=" .. tostring(self.pcFocusOff))
      end
      -- Retire the previous row first. Also clean any stale active rows
      -- left by a controller handoff or a nested dialog.
      for n = 1, self.numMenuItems do
        if n ~= i then
          local row = self.__entity:findChild("menuItem" .. n)
          if row and row.properties.Enabled ~= 0 and
             (n == old or row.properties.State == self.pcFocusOn) then
            row.properties.State = self.pcFocusOff
          end
        end
      end
      item.properties.State = self.pcFocusOn
    end)
  end
  if changed then PC06_unmark(self) else PC06_mark(self, item) end
  self.currentSelection = i
end

local function PC04_poll(self, kind, pad)
  local slots = 0
  local keyPage = false
  local choice = self.currentMenuItem or self.currentSelection or 1
  if kind == "front" then
    local screens = self.menuSystemParent.self.SCREENS
    if self.screenType and (self.screenType == screens.MissionArchive or
                            self.screenType == screens.DebugArchive) then
      kind = "archive"
    elseif self.screenType == screens.MainMenu then
      kind = "main"
    elseif self.pcSeventhLabel == "sPC_CHEATS" or self.pcKeyboardList or
           self.__entity.properties.ButtonName5 == stringTable.lookup("sPC_KEYBOARD") then
      kind = "settings"
    end
  elseif kind == "rows" or kind == "pauseRows" then
    local one = self.menuItem1Child
    local setting = one and one.self.settingKeyName
    if kind == "pauseRows" and self.pcNames and
       self.pcNames[6] == stringTable.lookup("sPC_CHEATS") and self.menuItem6Child.self.active and
       self.screenType ~= self.pauseParent.self.SCREENS.PauseSettingsVideo then
      kind = "pauseList"
    elseif _G.PC_keyboard and (self.pcKeyPage or
           (setting and string.sub(setting,1,6) == "PC/Key")) then
      slots = kind == "rows" and 4 or 7
      kind = "keys" .. slots
      keyPage = true
    end
  end
  _G.PC04_menuActive = true
  local popup = self.popup and self.popup ~= 0
  local exiting = (kind == "pause" and self.popup == 1 and self.currentSelection == 5)
               or (kind == "main" and self.popup == 5)
  local returning = kind == "pause" and self.popup == 1 and self.currentSelection == 4
  local front = kind == "main" or kind == "settings" or kind == "front" or
                kind == "rows" or kind == "controller" or kind == "controllerBack"
  local target = kind
  if returning then target = "returnDialog"
  elseif exiting then target = front and "frontExit" or "exitDialog"
  elseif popup then target = front and "frontPopup" or "popup" end
  local blocked = not popup and not keyPage and self.allowInput == false
  local event = stringTable.lookup("pcvideo:poll " .. target .. (blocked and " busy" or ""))
  local hover = string.sub(event,1,6) == "hover "
  if popup or blocked then
    PC06_unmark(self)
    return "",nil
  end
  if not hover and event ~= "" then PC06_unmark(self) end
  if event == "leave" then return "handled",nil end
  if event == "" and not keyPage then return "", nil end
  local hit = nil
  local action = event
  local _, _, sx, sy = string.find(event, hover and "^hover (%d+) (%d+)$" or "^click (%d+) (%d+)$")
  if sx then
    local x, y = tonumber(sx), tonumber(sy)
    local paused = kind == "pauseRows" or kind == "keys7" or kind == "pauseList"
    local frontRows = kind == "keys4" or kind == "rows"
    action = ""
    if paused or frontRows then
      local xmin, xmax = 210, 1050
      local cy, step, left = 314, 48, 686
      if paused then xmin,xmax,cy,left = 153,1150,236,789 end
      if x >= xmin and x <= xmax and y >= cy - 24 then
        local n = math.floor((y - cy + 24) / step) + 1
        if kind == "pauseRows" and type(self.pcRaised) == "number" then n = n + self.pcRaised end
        local item = self["menuItem" .. n .. "Child"]
        if n <= (keyPage and slots or (self.numMenuItems or 0)) and item and
           (keyPage or item.self.active ~= false) then
          hit = n
          if hover then
            action = "hover"
          elseif kind == "pauseList" then
            action = "accept"
          elseif keyPage then
            if (self.pcKeyFirst or 0) + n <= 2 and x >= left-26 and x < left+40 then
              action = "left"
            else
              action = "choose"
            end
          else
            action = "select"
            if x >= left - 26 and x < left + 40 then action = "left" end
            if x >= xmax - 54 then action = "right" end
          end
        end
      end
    elseif kind == "main" or kind == "settings" or (kind == "front" and self.buttonGroup) then
      local x0 = kind == "main" and 127 or 500
      if x >= x0 and x <= x0+333 then
        local n = choice + math.floor((y - 304 + 19) / 38)
        local count = self.pcExit and 7 or math.min(6,self.buttonGroup.numChildren or 6)
        if n >= 1 and n <= count then
          local tab = self.buttonGroup:findChild("menutab" .. n)
          if tab and tab.self.active ~= false and not (self.pcRaised and choice == 7 and n == 1) then
            if hover then
              PC06_mark(self, tab)
              stringTable.lookup("pcvideo:note KBM09 focus " .. kind .. " " .. n)
              return "handled",nil
            end
            if self.pcExit and self.PC_PlaceRows and choice ~= n then
              -- Use the same group positions as the stock 38px animation.
              self:PC_PlaceRows(n == 7, 207 - 38 * (math.min(n,6) - 1))
              self:PC_ShowFirstRow(n ~= 7)
              self.currentMenuItem, self.nextMenuItem = n,n
            end
            action,hit = "accept",n
          end
        end
      end
    elseif kind == "pause" then
      -- The list is in the left panel, not in the coordinate space
      -- of the nested PauseMenu child. Ignore the objective pane.
      if x >= 160 and x <= 632 and y >= 164 and y < 404 then
        local i = 1 + math.floor((y - 164) / 48)
        local item = self.__entity:findChild("menuItem" .. i)
        if i <= self.numMenuItems and item and item.properties.Enabled ~= 0 and item.properties.Enabled ~= false then
          -- The confirmation callback reads currentSelection again on a
          -- later tick. Store the clicked row before running the native branch.
          PC07_pause(self,i,item)
          if hover then return "handled",nil end
          PC06_unmark(self)
          action,hit = "accept",i
          stringTable.lookup("pcvideo:note KBM09 pause row " .. i)
        else
          action = "handled"
        end
      end
    end
  end
  if hover and not hit then
    if kind == "main" or kind == "settings" then
      stringTable.lookup("pcvideo:note KBM09 outside " .. kind .. " selected=" .. tostring(choice))
    end
    PC06_unmark(self)
    return "handled",nil
  end
  if keyPage then
    if action == "" and pad then
      if pad:binaryChannelChanged(_G.CancelKey) == 1 then action = "back"
      elseif pad:binaryChannelChanged(_G.AcceptKey) == 1 then action = "save" end
    end
    PC04_keys(self,slots,action,hit)
    return "handled",nil
  end
  if hit and (kind == "rows" or kind == "pauseRows" or kind == "pauseList") then
    if self.currentMenuItem ~= hit then self:SetMenuItem(hit) end
    if hover or action == "select" then return "handled",nil end
    if kind == "pauseList" then return action,hit end
    local row = self["menuItem" .. hit .. "Child"].self
    if row.pcSetting and row.numOptions > 1 and (action == "left" or action == "right") then
      local toggle = row.inputEntity
      local value = (toggle.self:GetSetting() + (action == "left" and -1 or 1) + row.numOptions) % row.numOptions
      toggle.properties.SettingValue = value
      toggle.self.toggleTextChild.properties.String = toggle.self.togglers[value]
      row:SendEventToFlowMgr({})
      return "handled",nil
    end
  end
  return action,hit
end

)lua";

// The archive callout receives display events. Its parent can own the pad
// reads. Observe the screen selection and the display updates independently.
inline int AttachArchiveLayout(std::string_view start,std::string& source) {
  const bool parent=start=="local MenuSystem = {";
  if(!parent && start!="local MissionArchive_callout = {") return -1;
  int edits=0;
  std::string result;
  size_t at=0;
  while(at<source.size()) {
    const auto end=source.find('\n',at);
    const auto line=std::string_view(source).substr(at,end==std::string::npos ?
                                                    source.size()-at : end-at);
    auto pos=line.find_first_not_of(" \t");
    auto code=pos==std::string_view::npos ? std::string_view{} : line.substr(pos);
    bool enter=false, leave=false;
    if(parent && (code.starts_with("if ") || code.starts_with("elseif ")) &&
       code.find("screenID")!=code.npos && code.find("==")!=code.npos &&
       code.find("self.SCREENS.")!=code.npos && code.find(" then")!=code.npos) {
      const auto rest=code.substr(code.find(" then")+5);
      if(rest.find_first_not_of(" \t\r")==rest.npos || rest.starts_with(" --")) {
        enter=code.find("Archive")!=code.npos;
        leave=code.find("self.SCREENS.MainMenu")!=code.npos;
      }
    }
    if(!parent && (code.starts_with("self.missionNameChild.properties.String =") ||
                   code.starts_with("self:DisplayDebugMissionInfo("))) {
      result+="\tstringTable.lookup(\"pcvideo:edit archiveDisplay\")\n";
      ++edits;
    }
    result.append(line);
    if(end!=source.npos) result+='\n';
    if(enter || leave) {
      result+=enter ? "\tstringTable.lookup(\"pcvideo:edit archive\")\n"
                    : "\tstringTable.lookup(\"pcvideo:edit leaveArchive\")\n";
      ++edits;
    }
    if(end==source.npos) break;
    at=end+1;
  }
  if(edits) source.swap(result);
  return edits;
}

// Keep the original pad expressions as the fallback, including popup handling.
// Adapt whitespace in the released scripts without depending on a line number.
inline int AttachMenuInput(std::string_view start,std::string& source) {
  using Pair=std::pair<std::string_view,std::string_view>;
  constexpr Pair handlers[]={{"menu","front"},{"PauseMenu","pause"},{"Evolution","mission"},
      {"Settings_callout","rows"},{"IGCSettingsMenu","pauseRows"},
      {"Settings_calloutController","controller"},{"IGCSettingsControllerMenu","pauseMap"},
      {"MissionArchive_callout","archive"}};
  std::string name, kind;
  for(auto [cls,id]:handlers) if(start=="local "+std::string(cls)+" = {") {
    name=cls; kind=id; break;
  }
  if(name.empty()) return -1;
  const std::string tag="function "+name+":";
  int changed=0;
  size_t begin=0;
  while((begin=source.find(tag,begin))!=std::string::npos) {
    auto end=source.find(tag,begin+tag.size());
    if(end==std::string::npos) end=source.size();
    const size_t head=source.find(')',begin);
    if(head>=end) {begin=end; continue;}
    std::string body=source.substr(head+1,end-head-1);
    if(body.find("pad:binaryChannelChanged")==std::string::npos ||
       (body.find("AcceptKey")==std::string::npos && body.find("CancelKey")==std::string::npos)) {
      begin=end; continue;
    }
    if(kind=="mission") {
      // Keep the briefing's own accept/cancel logic and its confirmation dialogs.
      const std::string prefix=R"lua(
  _G.PC04_menuActive = true
  -- Evolution can retain a popup object even on the briefing screen.
  -- An object reference alone does not establish that a modal is visible.
  local pcPopupType = type(self.popup)
  local pcVisible = self.popup == true or (pcPopupType == "number" and self.popup > 0)
  if pcPopupType == "table" then
    pcVisible = self.popup.visible == true or self.popup.isOpen == true
  end
  local pcLayout = pcVisible and "missionDialog" or "mission"
  if self.pcLastLayout ~= pcLayout then
    self.pcLastLayout = pcLayout
    stringTable.lookup("pcvideo:note KBM09 evolution " .. pcLayout .. " popup=" .. pcPopupType)
  end
  stringTable.lookup("pcvideo:poll " .. pcLayout)
)lua";
      source.insert(head+1,prefix);
      begin=end+prefix.size();
      ++changed;
      continue;
    }
    constexpr std::string_view call="pad:binaryChannelChanged";
    bool accepts=false, cancels=false;
    size_t at=0;
    while((at=body.find(call,at))!=std::string::npos) {
      auto close=body.find(')',at);
      if(close==std::string::npos) break;
      std::string expr=body.substr(at,close+1-at);
      constexpr Pair keys[]={{"AcceptKey","accept"},{"CancelKey","back"},
          {"ResetKey","reset"},{"Left","left"},{"Right","right"},{"Up","up"},{"Down","down"}};
      std::string action;
      for(auto [key,event]:keys) if(expr.find(key)!=std::string::npos) {
        action=event; break;
      }
      if(action.empty() || expr.find('(',expr.find('(')+1)!=std::string::npos) {
        at=close+1; continue;
      }
      accepts|=action=="accept";
      cancels|=action=="back";
      auto replacement="(pc04Action == \""+action+"\" and 1 or "+expr+")";
      if(kind=="front" || kind=="pause") replacement="pc06Pad("+replacement+")";
      if(kind=="pause" && (action=="up" || action=="down"))
        replacement="(pc04Hit and 0 or "+replacement+")";
      if(kind=="front" && action=="accept") replacement="pc04Accept("+replacement+")";
      body.replace(at,expr.size(),replacement);
      at+=replacement.size();
    }
    // Preserve the native accept branch, including the settings index map.
    const std::string field=kind=="pause"?"self.currentSelection":"self.currentMenuItem";
    if(kind!="rows") {
      at=0;
      while((at=body.find(field,at))!=std::string::npos) {
        auto op=body.find_first_not_of(" \t",at+field.size());
        if(op==std::string::npos || body.compare(op,2,"==")!=0) { at+=field.size(); continue; }
        auto replacement="(pc04Hit or "+field+")";
        body.replace(at,field.size(),replacement);
        at+=replacement.size();
      }
    }
    const auto args=source.substr(begin,head-begin);
    const auto open=args.find('(');
    const bool namedPad=open!=std::string::npos && args.find_first_not_of(" \t",open+1)!=std::string::npos &&
                        args.substr(args.find_first_not_of(" \t",open+1))=="pad";
    const std::string padArg=namedPad?",pad":"";
    // A controller diagram that reads only Cancel has one leftmost
    // Back prompt. Do not infer Accept from the first slot on that page.
    std::string layout=kind;
    if(cancels && !accepts && (kind=="controller" || kind=="pauseMap")) layout+="Back";
    std::string prefix="\n  local pc04Action,pc04Hit = PC04_poll(self,\""+layout+"\""+padArg+")\n"
                       "  if pc04Action == \"handled\" then return true end\n";
    if(kind=="pause") {
      // Use a numeric selection setter only when the shipped script actually
      // assigns its argument to currentSelection. Never call an accept handler.
      for(const std::string method:{"SetMenuItem","SetSelection","SetCurrentSelection","SelectMenuItem"}) {
        auto at=source.find("function PauseMenu:"+method+"(");
        if(at==source.npos) continue;
        auto open=source.find('(',at), close=source.find(')',open);
        if(close==source.npos) continue;
        auto arg=source.substr(open+1,close-open-1);
        const auto next=source.find(tag,close);
        auto setter=source.substr(close,next==source.npos?next:next-close);
        std::erase_if(arg,[](char c){ return c==' ' || c=='\t'; });
        std::erase_if(setter,[](char c){ return c==' ' || c=='\t'; });
        if(arg.empty() || arg.find(',')!=arg.npos ||
           setter.find("self.currentSelection="+arg)==setter.npos ||
           setter.find("FlowToScreen")!=setter.npos || setter.find("OpenPopup")!=setter.npos) continue;
        prefix="\n  self.pcFocusMethod = \""+method+"\"\n"+prefix;
        break;
      }
      if(source.find(".properties.State = 2")!=source.npos ||
         source.find(".properties.State=2")!=source.npos)
        prefix="\n  self.pcFadeState = 2\n"+prefix;
    }
    if(kind=="front" || kind=="pause") {
      prefix+=R"lua(  local function pc06Pad(value)
    if value == 1 then PC06_unmark(self) end
    return value
  end
)lua";
    }
    if(kind=="front") {
      // The title dispatches storage at 5 and the PC page at 6. Translate
      // the selection only on accept. Navigation keeps the visible indices.
      prefix+=R"lua(  local pc04Row = pc04Hit or self.currentMenuItem
  local function pc04Accept(value)
    if value == 1 and self.pcSeventhLabel == "sPC_CHEATS" then
      if pc04Row == 5 then pc04Hit = 6 elseif pc04Row == 6 then pc04Hit = 5 end
    end
    return value
  end
)lua";
    }
    source.replace(head+1,end-head-1,prefix+body);
    begin=head+1+prefix.size()+body.size();
    ++changed;
  }
  if(changed && kind!="mission") {
    // Only attach to a complete, standalone assignment. A native animation
    // can restore input after the last pad event and overwrite a preview.
    if(kind=="front" || kind=="rows" || kind=="pauseRows" || kind=="pause") {
      for(size_t line=0; line<source.size();) {
        auto end=source.find('\n',line);
        if(end==source.npos) break;
        auto text=std::string_view(source).substr(line,end-line);
        const auto first=text.find_first_not_of(" \t");
        if(first!=text.npos) {
          text=text.substr(first,text.find_last_not_of(" \t\r")-first+1);
          if(text=="self.allowInput = true" || text=="self.allowInput=true") {
            constexpr std::string_view hook="\tstringTable.lookup(\"pcvideo:edit reflow\")\n";
            source.insert(end+1,hook);
            end+=hook.size();
          }
        }
        line=end+1;
      }
    }
    source.insert(0,kMenuInput);
  }
  return changed;
}
} // namespace ironman::controls
