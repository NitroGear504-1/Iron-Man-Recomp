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

-- Pause settings reuse the same seven widgets. Changing ButtonName alone
-- does not repaint the text that was installed when the menu opened.
local function PC17_caption(item, text, previous)
  local row = item.self
  if row.SetText and pcall(row.SetText,row,text) then return "SetText" end
  -- Some row scripts expose the caption child directly. Only update text
  -- that matches this slot's old or new action name, never the value widget.
  local function update(child)
    local props = child and child.properties
    if props and (props.String == previous or props.String == text) then
      props.String = text
      return true
    end
  end
  if type(row) == "table" then
    for name,child in pairs(row) do
      if child ~= row.inputEntity and (type(child) == "userdata" or type(child) == "table") then
        local ok,found = pcall(update,child)
        if ok and found then return tostring(name) end
      end
    end
  end
  for _,name in ipairs({"text","buttonName","buttonText","label"}) do
    local ok,found = pcall(function() return update(item:findChild(name)) end)
    if ok and found then return name end
  end
  return "unresolved"
end

local function PC04_keys(self, slots, action, hit, pausedKeys)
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
      if self.pcMore and i > 4 then
        -- The front end has these rows from a second block of four.
        self.pcMore.properties["ButtonName" .. i - 4] = label
        item.properties.ButtonName = self.pcMore.properties["ButtonName" .. i - 4]
      elseif i > 5 then
        self["pcName" .. i] = stringTable.lookup(label)
        item.properties.ButtonName = self["pcName" .. i]
      else
        self.__entity.properties["ButtonName" .. i] = label
        item.properties.ButtonName = self.__entity.properties["ButtonName" .. i]
      end
      item:SetSettingsWidget(key)
      if pausedKeys then
        local old = (self.pcKeyFirst or 0) + i - 1
        local ok,via = pcall(PC17_caption,item,stringTable.lookup(label),stringTable.lookup("sPC_BIND" .. old))
        if i == 1 and first ~= self.pcKeyFirst then
          stringTable.lookup("pcvideo:note KBM17 first=" .. first .. " caption=" .. tostring(via))
        end
      end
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

-- Prefer the same focus routine as the D-pad. A State of zero can
-- leave the previous highlight drawn, even when the property reads zero.
local function PC07_pause(self, i, item)
  local old = self.currentSelection
  if old == i then return end
  local focus = self.pcFocusMethod and self[self.pcFocusMethod]
  if focus and pcall then
    local ok = pcall(focus, self, i)
    if ok and self.currentSelection == i then return end
  end
  local previous = old and self.__entity:findChild("menuItem" .. old)
  if previous and pcall then
    pcall(function()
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
  self.currentSelection = i
end

local function PC04_poll(self, kind, pad)
  -- Extra front-end rows share the parent's input tick.
  if kind == "rows" and self.pcPart then return "handled",nil end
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
      -- The profile or callout may still be loading when the main menu appears.
      if self.PC_StartupBrightness and self.allowInput ~= false then self:PC_StartupBrightness() end
    elseif self.pcSettingsList or (screens.SettingsMenu and self.screenType == screens.SettingsMenu) then
      kind = "settings"
    end
  elseif kind == "rows" or kind == "pauseRows" then
    local one = self.menuItem1Child
    local setting = one and one.self.settingKeyName
    if kind == "pauseRows" and self.screenType and self.screenType == self.pauseParent.self.SCREENS.PauseSettings then
      kind = "pauseList"
    elseif _G.PC_page == "Keyboard" and (self.pcKeyPage or
           (setting and string.sub(setting,1,6) == "PC/Key")) then
      slots = 7
      kind = kind == "rows" and "frontKeys" or "pauseKeys"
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
  if event == "stuck" then
    stringTable.lookup("pcvideo:note KBM09 " .. target .. " input was off, state=" .. tostring(self.__entity.properties.State) ..
      " animation=" .. tostring(self.currentAnimation) .. " playing=" .. tostring(self.sidecarAnimationHook and self.sidecarAnimationHook.isPlaying) ..
      " row=" .. tostring(self.currentMenuItem) .. "/" .. tostring(self.nextMenuItem))
    -- Finish the step that did not end, if there was one.
    local next = self.nextMenuItem
    if type(next) == "number" and next >= 1 and next <= (self.pcRowCount or self.numMenuItems or 0) then
      self.currentMenuItem = next
    end
    self.allowInput = true
    blocked = false
    event = ""
  end
  local hover = string.sub(event,1,6) == "hover "
  if self.pcAim then
    local aim = self.pcAim
    -- Keep the absolute target across the game's own busy/ready ticks.
    -- Drop it if navigation leaves the interval or another page takes over.
    if popup or event == "leave" or aim.page ~= self.screenType or
       choice < math.min(aim.from,aim.row) or choice > math.max(aim.from,aim.row) then
      self.pcAim = nil
    elseif choice == aim.row then
      aim.from = choice
    end
  end
  if popup or blocked then return "",nil end
  if event == "leave" then return "handled",nil end
  if event == "" and not keyPage then return "", nil end
  local hit = nil
  local action = event
  local _, _, sx, sy = string.find(event, hover and "^hover (%d+) (%d+)$" or "^click (%d+) (%d+)$")
  if sx then
    local x, y = tonumber(sx), tonumber(sy)
    local paused = kind == "pauseRows" or kind == "pauseKeys" or kind == "pauseList"
    local frontRows = kind == "frontKeys" or kind == "rows"
    action = ""
    if paused or frontRows then
      local xmin, xmax = 210, 1050
      local cy, step, left = 314, 48, 686
      if paused then xmin,xmax,cy,left = 153,1150,236,789 end
      if x >= xmin and x <= xmax and y >= cy - 24 and y < cy - 24 + step * (keyPage and slots or 7) then
        local n = math.floor((y - cy + 24) / step) + 1
        if (kind == "pauseRows" or kind == "pauseList") and type(self.pcRaised) == "number" then n = n + self.pcRaised end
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
      local x0 = kind == "main" and 116 or 500
      if x >= x0 and x <= (kind == "main" and 462 or x0+333) then
        local band = math.floor((y - 304 + 19) / 38)
        -- The list moves under a fixed selection strip. Repeated samples
        -- and a click in the same band belong to the item just focused.
        local aim = self.pcAim
        local n = choice + band
        if aim and (aim.band == band or (not hover and math.abs(y-304-38*aim.band) <= 22)) then
          n = aim.row
        end
        local count = self.pcRowCount or math.min(6,self.buttonGroup.numChildren or 6)
        if n >= 1 and n <= count and n > choice - 6 then
          local tab = self.PC_Tab and self:PC_Tab(n) or self.buttonGroup:findChild("menutab" .. n)
          if tab and tab.self.active ~= false and tab.self.active ~= 0 then
            if hover then
              -- One physical wheel step at a time keeps the native animation,
              -- sounds, disabled-item rules and extended list scrolling.
              if aim and aim.band == band and aim.row == n and aim.from == choice then
                return "handled",nil
              end
              if choice ~= n then
                local step = n < choice and "aimUp" or "aimDown"
                if PC04_edit(step) ~= "1" then return "handled",nil end
                -- For a fast sweep, cover up to two rows per animation.
                -- Leave the last two and all short moves to the title.
                if aim and aim.band == band and math.abs(n-choice) >= 3 and self.PC_PlaceRows and self.PC_Tab then
                  local lead = choice + (n < choice and -1 or 1)
                  local nextTab = self:PC_Tab(lead)
                  if nextTab and nextTab.self.active ~= false and nextTab.self.active ~= 0 then
                    self:PC_PlaceRows(math.max(0,lead-6),207-38*(math.min(lead,6)-1))
                    self:PC_ShowRows(lead)
                    self.currentMenuItem,self.nextMenuItem = lead,lead
                    choice = lead
                  end
                end
              end
              self.pcAim = {page=self.screenType,band=band,row=n,from=choice}
              stringTable.lookup("pcvideo:note KBM13 aim " .. kind .. " " .. choice .. " to " .. n)
              return "handled",nil
            end
            -- Direct clicks can still accept the pointed row immediately.
            if self.PC_PlaceRows and choice ~= n then
              self:PC_PlaceRows(math.max(0,n-6), 207 - 38 * (math.min(n,6) - 1))
              self:PC_ShowRows(n)
              self.currentMenuItem, self.nextMenuItem = n,n
            end
            self.pcAim = nil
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
          action,hit = "accept",i
          stringTable.lookup("pcvideo:note KBM09 pause row " .. i)
        else
          action = "handled"
        end
      end
    end
  end
  if hover and not hit then
    self.pcAim = nil
    if kind == "main" or kind == "settings" then
      stringTable.lookup("pcvideo:note KBM09 outside " .. kind .. " selected=" .. tostring(choice))
    end
    return "handled",nil
  end
  if keyPage then
    if action == "" and pad then
      if pad:binaryChannelChanged(_G.CancelKey) == 1 then action = "back"
      elseif pad:binaryChannelChanged(_G.AcceptKey) == 1 then action = "save"
      elseif pad:binaryChannelChanged(_G.Keys.PS2SQUARE) == 1 then action = "reset"
      elseif pad:binaryChannelChanged(_G.Keys.PS2DY) == 1 then
        action = pad:channel(_G.Keys.PS2DY) < 0 and "down" or "up"
      elseif pad:binaryChannelChanged(_G.Keys.PS2DX) == 1 then
        action = pad:channel(_G.Keys.PS2DX) < 0 and "left" or "right"
      end
    end
    PC04_keys(self,slots,action,hit,kind == "pauseKeys")
    return "handled",nil
  end
  if hit and (kind == "rows" or kind == "pauseRows" or kind == "pauseList") then
    if self.currentMenuItem ~= hit then self:SetMenuItem(hit) end
    if hover or action == "select" then return "handled",nil end
    if kind == "pauseList" then return action,hit end
    local row = self["menuItem" .. hit .. "Child"].self
    if not row.pcSetting and (action == "left" or action == "right") then
      -- Stock controls use the title's own toggle or meter. Let it handle
      -- limits, notifications and the pending Confirm/Cancel transaction.
      local widget = row.inputEntity and row.inputEntity.self
      if widget and widget.UpdateSetting then
        widget:UpdateSetting(action == "left" and -1 or 1)
        stringTable.lookup("pcvideo:note KBM21 native arrow " .. hit .. " " .. action)
        return "handled",nil
      end
      -- Some widgets route changes through the parent pad listener.
      PC04_edit(action == "left" and "arrowLeft" or "arrowRight")
      stringTable.lookup("pcvideo:note KBM21 pad arrow " .. hit .. " " .. action)
      return "handled",nil
    end
    if row.pcSetting and row.numOptions > 1 and (action == "left" or action == "right") then
      local toggle = row.inputEntity
      if row.pcSlider then
        toggle.self:UpdateSetting(action == "left" and -1 or 1)
        return "handled",nil
      end
      if row == _G.PC_smoothingRow and _G.PC_upscalerRow and
         _G.PC_upscalerRow.inputEntity.self:GetSetting() > 0 then
        return "handled",nil
      end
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

// Evolution reuses a single input handler and popup entity between screens.
// Read the active page at dispatch, including the first event after Back.
inline constexpr std::string_view kMissionInput = R"lua(
local function PC12_dialog(self)
  local box = self.popup
  if box == true or (type(box) == "number" and box > 0) then return "popup" end
  if self.popupOpen == true then return "popupOpen" end
  if self.popupVisible == true then return "popupVisible" end
  if self.showingPopup == true then return "showingPopup" end
  if self.popupActive == true then return "popupActive" end
  if self.inPopup == true then return "inPopup" end
  if type(box) ~= "table" and type(box) ~= "userdata" then return false end
  local ui = box.self or box
  if ui.pcDialogOpen ~= nil then return ui.pcDialogOpen == true and "lifecycle" or false end
  -- Evolution keeps the popup and its painted child canvas on the normal
  -- briefing. A child's color says nothing about the parent's visibility.
  if ui.isOpen == true then return "isOpen" end
  return type(box) == "table" and (ui.visible == true or ui.isVisible == true) and "visible" or false
end

local function PC12_name(self, page)
  local ids = self.SCREENS or {}
  if page == nil then return nil end
  if type(page) == "table" then
    page = page.screenID or page.screenId or page.screenName or page.name or page.id
    if page == nil then return nil end
  end
  if page == ids.Briefing or page == "Briefing" then return "briefing" end
  if page == ids.Suit or page == "Suit" then return "suits" end
  if page == ids.Slot or page == "Slot" then return "equipment" end
  if page == ids.Weapon or page == ids.Module or page == ids.Upgrade or
     page == "Weapon" or page == "Module" or page == "Upgrade" then return "components" end
end

local function PC12_page(self)
  local page = PC12_name(self,self.currentScreen) or PC12_name(self,self.CurrentScreen)
      or PC12_name(self,self.currentScreenID) or PC12_name(self,self.screenID)
      or PC12_name(self,self.screenType) or PC12_name(self,self.screen)
      or PC12_name(self,self.currentScreenInfo) or PC12_name(self,self.activeScreen)
      or PC12_name(self,self.currentScreenId) or PC12_name(self,self.CurrentScreenID)
  if page then return page end
  local flow = _G.director.self.sidecarMgr.self.flow
  if flow and flow.self then return PC12_name(self,flow.self.currentScreenInfo) end
end

-- Observe only the row the native menu actually selected. Its navigation
-- also updates the registry key, stats, hologram and movie. Changing
-- CurrentSuit and the highlight directly skips part of that work.
local function PC14_track(self,page,n)
  if type(n) == "number" and n >= 1 and n <= 7 then
    if page ~= "equipment" and page ~= "components" and self.screenMenu and self.SCREENS then
      local ids = self.SCREENS
      if ids.Slot and page == self.screenMenu[ids.Slot] then page = "equipment"
      elseif (ids.Module and page == self.screenMenu[ids.Module]) or
             (ids.Weapon and page == self.screenMenu[ids.Weapon]) then page = "components" end
    end
    if page == "equipment" then self.pc14Slot = n end
    if page == "components" then self.pc14Part = n end
  end
  return n
end

local function PC14_rows(self,layout)
  if layout == "suits" then
    local above = self.suitsAbove or 0
    return (self.CurrentSuit or 0)-above, math.min(7,(self.totalNumSuits or 0)-above)
  elseif layout == "equipment" then
    return self.pc14Slot or self.CurrentSlot or self.currentSlot or 0,6
  elseif layout == "components" then
    local selected = self.pc14Part or self.CurrentModule or self.currentModule or 0
    local count = self.totalNumModules or self.numModules
    if type(count) ~= "number" then count = selected end
    return selected, math.min(7,count)
  end
  return 0,0
end

-- Slot and Module keep their screen id and popup entity while a question
-- is on top. Track the action that opened it, not the mouse position.
local function PC15_open(self,reason,single)
  self.pc15Dialog = {page=self.pcLastLayout, row=self.pc14Current,
                     reason=reason, single=single}
end

-- The same module action can ask for confirmation or just display OK.
-- Preserve the exact localization key passed to the original method.
local function PC15_button(self,label,single)
  if type(self) == "table" and self.pc15Dialog then self.pc15Dialog.single = single end
  return label
end

local function PC14_edge(self,key,value)
  if value == 1 then
    local layout = self.pcLastLayout
    if layout == "missionDialog" or layout == "missionOK" then
      if key == "accept" or key == "back" then
        self.pc14Confirm,self.pc15Dialog = nil,nil
      end
    elseif self.allowInput ~= false then
      if layout == "equipment" then
        if key == "accept" and self.pc14Current == 1 then
          self.pc14Confirm = true
        elseif self.pc14Current > 1 then
          if key == "upgrade" then
            PC15_open(self,"upgradeTech",false)
          elseif key == "accept" and self.configurable ~= true then
            PC15_open(self,"noAccess",true)
          end
        end
      elseif layout == "components" and key == "accept" then
        PC15_open(self,"module",false)
      end
    end
  end
  return value
end

local function PC12_mission(self, screen, observesX)
  _G.PC04_menuActive = true
  local ok, modal = pcall(PC12_dialog,self)
  local page = PC12_name(self,screen)
  if not page then
    local known, fallback = pcall(PC12_page,self)
    if known then page = fallback end
  end
  if page ~= "equipment" then self.pc14Confirm = nil end
  local dialog = self.pc15Dialog
  if dialog then
    -- Drop stale intent on a native page/selection change, including Back.
    local valid,row = pcall(PC14_rows,self,page)
    if dialog.page ~= page or (valid and type(row) == "number" and row > 0 and
                               dialog.row > 0 and dialog.row ~= row) then
      self.pc15Dialog,dialog = nil,nil
    else
      ok,modal = true,dialog.reason
    end
  end
  if self.pc14Confirm then ok,modal = true,"confirmArmor" end
  local layout = ok and modal and "missionDialog" or page or "mission"
  if dialog and dialog.single then layout = "missionOK" end
  if self.pcLastLayout ~= layout then
    self.pcLastLayout = layout
    stringTable.lookup("pcvideo:note KBM13 page " .. layout .. " base=" .. tostring(page) ..
      " popup=" .. type(self.popup) .. " modal=" .. tostring(ok and modal or (not ok and "unavailable" or "none")))
    if layout == "mission" and type(self) == "table" then
      for k,v in pairs(self) do
        if type(k) == "string" and (type(v) == "number" or type(v) == "boolean" or type(v) == "string") then
          local key = string.lower(k)
          if string.find(key,"screen") or string.find(key,"popup") or string.find(key,"state") then
            stringTable.lookup("pcvideo:note KBM12 field " .. k .. "=" .. tostring(v))
          end
        end
      end
    end
  end
  local list = layout == "suits" or layout == "equipment" or layout == "components"
  local busy = list and self.allowInput == false
  local request = layout
  if list then
    local read,selected,rows = pcall(PC14_rows,self,layout)
    if not read or type(selected) ~= "number" or type(rows) ~= "number" or
       selected < 1 or selected > rows then selected,rows = 0,0 end
    if self.pc14Current ~= selected or self.pc14List ~= layout then
      if selected == 0 and type(self) == "table" then
        for key,v in pairs(self) do
          if type(key) == "string" and type(v) == "number" then
            local k = string.lower(key)
            if string.find(k,"slot") or string.find(k,"module") or string.find(k,"select") then
              stringTable.lookup("pcvideo:note KBM14 field " .. key .. "=" .. v)
            end
          end
        end
      end
      stringTable.lookup("pcvideo:note KBM14 " .. layout .. " row " .. selected .. "/" .. rows)
      self.pc14List,self.pc14Current = layout,selected
    end
    request = layout .. "/" .. math.floor(selected) .. "/" .. math.floor(rows)
    -- Core Systems is the second Slot row. Without a module count the
    -- reported rows only cover the current selection and those above it.
    if layout == "components" and selected > 0 and
       (self.pc14Slot or self.CurrentSlot or self.currentSlot) == 2 and
       type(self.totalNumModules or self.numModules) ~= "number" then
      request = request .. "/core"
    end
  end
  local action = stringTable.lookup("pcvideo:poll " .. request .. (busy and " busy" or ""))
  if action == "upgrade" then
    -- Prefer the received X edge so a canceled pulse cannot open a phantom
    -- dialog. Fall back to the request only for handlers without an X test.
    if not observesX then PC14_edge(self,"upgrade",1) end
    return "handled"
  end
  return action
end

)lua";

// Prefer the field used by the native input handler itself. Accept only
// a plain member used to test both pages, never executable source text.
inline std::string MissionScreenField(std::string body) {
  std::erase_if(body,[](char c){ return c==' ' || c=='\t'; });
  constexpr std::string_view suit="==self.SCREENS.Suit";
  constexpr std::string_view valid="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
  for(size_t at=0;(at=body.find(suit,at))!=body.npos;at+=suit.size()) {
    auto first=body.find_last_not_of(valid,at-1);
    if(first==body.npos || first<4 || first+1==at || body.compare(first-4,5,"self.")!=0) continue;
    if(body[first+1]>='0' && body[first+1]<='9') continue;
    auto field=body.substr(first-4,at-first+4);
    if(body.find(field+"==self.SCREENS.Briefing")!=body.npos) return field;
  }
  return "nil";
}

// A retained entity is not a modal flag. When the popup script exposes
// a paired lifecycle, observe both ends on that instance, never globally.
inline int AttachMissionDialog(std::string& source) {
  for(auto [show,hide] : {std::pair{"Open","Close"}, {"Show","Hide"},
                           {"OpenPopup","ClosePopup"}, {"ShowPopup","HidePopup"},
                           {"DisplayPopup","HidePopup"}, {"Display","Hide"}, {"OnShow","OnHide"}}) {
    auto endOfHeader=[&](const char* name) {
      const auto tag=std::string("function Evolution_popup:")+name;
      auto at=source.find(tag);
      if(at==source.npos || source.find_first_not_of(" \t",source.rfind('\n',at)+1)!=at) return source.npos;
      auto args=source.find_first_not_of(" \t",at+tag.size());
      if(args==source.npos || source[args]!='(') return source.npos;
      const auto end=source.find(')',args);
      return end<source.find('\n',at) ? end : source.npos;
    };
    const auto open=endOfHeader(show), close=endOfHeader(hide);
    if(open==source.npos || close==source.npos) continue;
    auto hook=[&](size_t at) {
      source.insert(at+1,at==open ? "\n  self.pcDialogOpen = true\n"
                                  : "\n  self.pcDialogOpen = false\n");
    };
    hook(open>close?open:close);
    hook(open>close?close:open);
    return 2;
  }
  return 0;
}

// Preserve the original argument and call exactly once. Ignore unrelated
// widgets and non-standalone calls. Observe the row actually used by the
// title even if the slot enum differs from its visible one-based index.
inline void ObserveGearRows(std::string& source) {
  constexpr std::string_view call=":SetSelection(";
  for(size_t start=0;start<source.size();) {
    auto end=source.find('\n',start);
    if(end==source.npos) end=source.size();
    auto line=std::string_view(source).substr(start,end-start);
    const auto first=line.find_first_not_of(" \t");
    const auto at=line.find(call);
    if(first!=line.npos && at!=line.npos &&
       (line.substr(first).starts_with("self.screenMenu[") ||
        line.substr(first).starts_with("screenMenuChild:"))) {
      const auto close=line.find_last_not_of(" \t\r;");
      const bool slot=line.find("Slot")!=line.npos || line.find("slot")!=line.npos;
      const bool part=line.find("Module")!=line.npos || line.find("module")!=line.npos ||
                      line.find("Weapon")!=line.npos;
      const bool child=line.substr(first,at-first)=="screenMenuChild";
      if(close>at+call.size() && line[close]==')' && (slot || part || child) &&
         line.find("--")==line.npos && line.find(';',at)>=close) {
        const std::string prefix=child?"PC14_track(self,screenMenuChild,":
            part?"PC14_track(self,\"components\",":"PC14_track(self,\"equipment\",";
        source.insert(start+close,")");
        source.insert(start+at+call.size(),prefix);
        end+=1+prefix.size();
      }
    }
    start=end+1;
  }
}

// Only observe standalone button arguments. Skip comments, unrelated text,
// and table declarations. No translated UI strings are inspected.
inline void ObserveGearButtons(std::string& source) {
  for(auto [label,single] : {std::pair{"sUI_GLOBAL_BUTTONS_OK","true"},
                             std::pair{"sUI_GLOBAL_BUTTONS_YES","false"}}) {
    for(char quote : {'"', '\''}) {
      const auto token=quote+std::string(label)+quote;
      for(size_t at=0;(at=source.find(token,at))!=source.npos;) {
        const auto first=source.rfind('\n',at)+1;
        const auto before=source.find_last_not_of(" \t\r\n",at-1);
        const auto after=source.find_first_not_of(" \t\r\n",at+token.size());
        if(at && before!=source.npos && after!=source.npos &&
           (source[before]=='(' || source[before]==',') &&
           (source[after]==')' || source[after]==',') &&
           source.find("--",first)>=at) {
          const auto arg="PC15_button(self,"+token+","+single+")";
          source.replace(at,token.size(),arg);
          at+=arg.size();
        } else at+=token.size();
      }
    }
  }
}

// Only synthesize the requested edge where the active popup actually
// reads that button. Keep native guards and all physical input intact.
inline int AttachStorageInput(std::string_view name,std::string& source) {
  const std::string tag="function "+std::string(name)+":";
  const auto fn=source.find(tag+"HandleInput");
  if(fn==source.npos) return 0;
  const auto next=source.find(tag,fn+tag.size());
  auto body=source.substr(fn,next-fn);
  int mask=0;
  constexpr std::string_view read=":binaryChannelChanged";
  for(size_t at=0;(at=body.find(read,at))!=body.npos;) {
    auto begin=body.find_last_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.",at-1)+1;
    const auto receiver=body.substr(begin,at-begin);
    const auto open=body.find_first_not_of(" \t",at+read.size());
    const auto end=body.find(')',at);
    if(end==body.npos) break;
    at+=read.size();
    if(receiver.empty() || receiver.front()=='.' || open>=end ||
       body[open]!='(' || body.find('(',open+1)<end ||
       body.find("--",body.rfind('\n',begin)+1)<begin) continue;
    const auto key=body.substr(open+1,end-open-1);
    int bit=key.find("AcceptKey")!=key.npos?1:key.find("CancelKey")!=key.npos?2:
            key.find("PS2TRIANGLE")!=key.npos?4:0;
    if(!bit) continue;
    const auto call=body.substr(begin,end+1-begin);
    const std::string replacement=std::string("(stringTable.lookup(\"pcvideo:edit storage")+
        (bit==1?"A":bit==2?"B":"Y")+"\") == \"1\" and 1 or "+call+")";
    body.replace(begin,call.size(),replacement);
    at=begin+replacement.size();
    mask|=bit;
  }
  if(mask!=7) return 0;
  source.replace(fn,next-fn,body);
  return 1;
}

// Keep the original pad expressions as the fallback, including popup handling.
// Adapt whitespace in the released scripts without depending on a line number.
inline int AttachMenuInput(std::string_view start,std::string& source) {
  if(start=="local UI_Global_popup ") return AttachStorageInput("UI_Global_popup",source);
  if(start=="local UI_FrontEnd_popup ") return AttachStorageInput("UI_FrontEnd_popup",source);
  if(start=="local Evolution_popup = {") return AttachMissionDialog(source);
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
    constexpr std::string_view call="pad:binaryChannelChanged";
    bool accepts=false, cancels=false, observesX=false;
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
      if(kind=="mission" && action!="accept" && action!="back") {
        if(expr.find("PS2SQUARE")==expr.npos && expr.find("UpgradeKey")==expr.npos) {
          at=close+1; continue;
        }
        action="upgrade";
      }
      if(action.empty() || expr.find('(',expr.find('(')+1)!=std::string::npos) {
        at=close+1; continue;
      }
      accepts|=action=="accept";
      cancels|=action=="back";
      observesX|=action=="upgrade";
      auto replacement=action=="upgrade" ? expr : "(pc04Action == \""+action+"\" and 1 or "+expr+")";
      if(kind=="mission")
        replacement="PC14_edge(self,\""+action+"\","+replacement+")";
      if(kind=="pause" && (action=="up" || action=="down"))
        replacement="(pc04Hit and 0 or "+replacement+")";
      body.replace(at,expr.size(),replacement);
      at+=replacement.size();
    }
    // Preserve the native accept branch, including the settings index map.
    const std::string field=kind=="pause"?"self.currentSelection":"self.currentMenuItem";
    if(kind!="rows" && kind!="mission") {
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
    if(kind=="mission") {
      // Substitute one edge inside this input callback only. A timed
      // controller pulse can reach the next page after a flow change.
      prefix="\n  local pc04Action = PC12_mission(self,"+MissionScreenField(body)+(observesX?",true)":",false)")+"\n"
             "  if pc04Action == \"handled\" then return true end\n";
    }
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
    source.replace(head+1,end-head-1,prefix+body);
    begin=head+1+prefix.size()+body.size();
    ++changed;
  }
  if(changed && kind=="mission") {
    ObserveGearRows(source);
    ObserveGearButtons(source);
    source.insert(0,kMissionInput);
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
