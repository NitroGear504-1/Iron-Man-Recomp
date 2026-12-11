// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
// Headless regression check against the built SDK, using its real keyboard pad
// and merge path. Events enter IInputSystem, never the desktop or a game save.
#include <rex/app/app.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/input_system.h>
#include <rex/platform/process.h>
#include "hid/partial_hover_gesture.h"
#include <array>
#include <cstddef>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
static_assert(sizeof(rex::hid::PadState) == 12);
static_assert(offsetof(rex::hid::PadState, left_trigger) == 2);
static_assert(offsetof(rex::hid::PadState, right_trigger) == 3);
rex::hid::PadState physical;
unsigned checks = 0;
void Check(bool value, const char* message) {
  ++checks;
  if (!value) throw std::runtime_error(message);
}

void CheckGestureTiming() {
  using Gesture = rex::hid::detail::HoverClickGesture;
  using namespace std::chrono_literals;
  const auto start = Gesture::Clock::time_point{};
  for (const auto gap : {249ms, 250ms, 251ms}) {
    Gesture gesture;
    gesture.Edge(true, false, start, 250ms);
    Check(!gesture.Partial(), "first press has no delay");
    gesture.Edge(true, false, start + 5ms, 250ms);
    Check(!gesture.Partial(), "duplicate down is not an edge");
    gesture.Edge(false, false, start + 30ms, 250ms);
    gesture.Edge(true, true, start + 40ms, 250ms);
    Check(!gesture.Partial(), "repeat cannot create second press");
    gesture.Edge(true, false, start + gap, 250ms);
    Check(gesture.Partial() == (gap <= 250ms), "inclusive down-to-down boundary");
    gesture.Edge(false, false, start + gap + 1ms, 250ms);
    Check(!gesture.Partial(), "release clears latch");
    gesture.Edge(true, false, start + gap + 2ms, 250ms);
    Check(gesture.Partial() == (gap > 250ms), "successful pairs do not overlap; expired pairs restart");
    gesture.Reset(true);
    gesture.Edge(true, false, start + gap + 3ms, 250ms);
    Check(!gesture.Partial(), "reset preserves held edge guard");
    gesture.Edge(false, false, start + gap + 4ms, 250ms);
    gesture.Edge(true, false, start + gap + 5ms, 250ms);
    Check(!gesture.Partial(), "reset discarded click history");
  }
}
class Pad final : public rex::hid::IInputDriver {
 public:
  std::string_view GetName() const override { return "input02f_test"; }
  rex::Result<void> Initialize(rex::IDriverContext&) override { return {}; }
  void Shutdown() override {}
  rex::u64 GetDeviceRevision() const override { return 1; }
  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    rex::hid::PadDevice d; d.id = rex::hid::PadDeviceID{1}; d.name = "test pad";
    d.identity.xinput_slot = 0; out.push_back(d);
  }
  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID) override { return physical; }
  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID) override { return rex::hid::PadCapabilities{}; }
  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID, const rex::hid::PadVibration&) override { return {}; }
};
std::unique_ptr<rex::IDriver> Create() { return std::make_unique<Pad>(); }
class Provider final : public rex::IModule, public rex::IDriverModule {
 public:
  // Upstream v0.13.0 resolves an interface only from the modules that list it,
  // so the provider must declare the driver interface it serves. The SDK's own
  // driver provider modules declare it the same way.
  REX_MODULE_SERVES(::rex::IDriverModule)
  std::string_view GetName() const override { return "input02f_test"; }
  rex::Result<void> Connect(rex::IInterfaceFactory&) override { return {}; }
  void Disconnect() override {}
  rex::Result<void> Init() override { return {}; }
  void Shutdown() override {}
  rex::IInterface* QueryInterface(std::string_view n, rex::u32 v) override {
    return rex::FindModuleInterface<rex::IDriverModule>(*this, n, v);
  }
  std::span<const rex::DriverRegistration> GetDrivers() const override { return drivers; }
 private:
  static constexpr std::array drivers{rex::DriverRegistration{rex::DriverType::kInput, "input02f_test", {}, &Create}};
};
class Test final : public rex::app::App {
 public:
  Test() : App("input02f_test") {}
 protected:
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override { modules.push_back(&provider); }
  rex::Result<void> OnInit() override {
    try {
    auto& in = GetInput();
    CheckGestureTiming();
    const bool enabled = rex::platform::GetEnvironmentValue("IRONMAN_PARTIAL_HOVER").value_or("") == "1";
    const auto key = rex::platform::GetEnvironmentValue("IRONMAN_PARTIAL_HOVER_KEY").value_or("V");
    const auto style = rex::platform::GetEnvironmentValue("IRONMAN_PARTIAL_HOVER_STYLE").value_or("modifier");
    const auto interval = rex::platform::GetEnvironmentValue("IRONMAN_PARTIAL_HOVER_DOUBLE_CLICK_MS").value_or("250");
    const bool accepts = enabled && style == "modifier" && (key == "V" || key == "P");
    const bool clicks = enabled && style == "double_click" && (interval == "250" || interval == "1000");
    const auto modifier = (key == "V" || key == "P" || key == "W")
        ? in.ParseVirtualKey(key) : rex::VirtualKey::kV;
    auto event = [&](rex::InputEvent::Type type, rex::VirtualKey k = rex::VirtualKey::kNone) {
      rex::InputEvent e; e.type = type; e.key = k; in.OnInputEvent(e);
    };
    auto down = [&](rex::VirtualKey k) { event(rex::InputEvent::Type::kKeyDown, k); };
    auto up = [&](rex::VirtualKey k) { event(rex::InputEvent::Type::kKeyUp, k); };
    auto rmb = [&](bool held, bool repeat = false) {
      rex::InputEvent mouse;
      mouse.type = held ? rex::InputEvent::Type::kButtonDown : rex::InputEvent::Type::kButtonUp;
      mouse.button = rex::MouseButton::kRight;
      mouse.repeat = repeat;
      in.OnInputEvent(mouse);
    };
    auto read = [&] { auto r = in.GetState(0); Check(bool(r), "pad read"); return r->state; };
    event(rex::InputEvent::Type::kFocusGained); in.SetInputCaptured(true);
    Check(read().left_trigger == 0, "neutral");
    down(modifier); Check(read().left_trigger == 0, "modifier alone");
    down(rex::VirtualKey::kZ); Check(read().left_trigger == (accepts ? 128 : 255), "modified hover");
    up(modifier); Check(read().left_trigger == 255, "release modifier gives full hover");
    down(modifier); up(rex::VirtualKey::kZ); Check(read().left_trigger == 0, "release trigger");
    rex::InputEvent mouse; mouse.type = rex::InputEvent::Type::kButtonDown; mouse.button = rex::MouseButton::kRight;
    in.OnInputEvent(mouse); Check(read().left_trigger == (accepts ? 128 : 255), "RMB also supports modifier");
    mouse.type = rex::InputEvent::Type::kButtonUp; in.OnInputEvent(mouse);
    event(rex::InputEvent::Type::kFocusLost); event(rex::InputEvent::Type::kFocusGained);
    down(rex::VirtualKey::kZ); Check(read().left_trigger == 255, "focus loss cleared held modifier");
    up(rex::VirtualKey::kZ);
    for (unsigned value = 0; value < 256; ++value) {
      physical.left_trigger = static_cast<rex::u8>(value);
      physical.right_trigger = static_cast<rex::u8>(255 - value);
      const auto r = read();
      Check(r.left_trigger == value && r.right_trigger == 255 - value, "physical analog resolution");
    }
    physical = {}; down(modifier); down(rex::VirtualKey::kZ);
    physical.left_trigger = 210; Check(read().left_trigger == (accepts ? 210 : 255), "max merge preserves physical pressure");
    in.AcquireUIBlock(); Check(read().left_trigger == 0, "UI block"); in.ReleaseUIBlock();
    physical = {}; up(modifier); up(rex::VirtualKey::kZ);
    auto guide = in.GetKeyBindings().FindBySetting("hid.keybind_guide");
    auto source = in.ParseInputSource(key); Check(bool(guide) && bool(source), "conflict setup");
    Check(in.GetKeyBindings().SetSources(*guide, std::span(&*source, 1)), "set conflict");
    down(modifier); down(rex::VirtualKey::kZ);
    Check(read().left_trigger == 255, "bound modifier rejected");
    up(modifier); up(rex::VirtualKey::kZ);
    if (style != "modifier") {
      using namespace std::chrono_literals;
      const int second = clicks ? 128 : 255;
      const auto pair = [&] { rmb(true); rmb(false); rmb(true); };
      rmb(true);
      Check(read().left_trigger == 255, "RMB first press immediately full");
      rmb(true, true); rmb(true);
      Check(read().left_trigger == 255, "repeat and duplicate down leave full");
      rmb(false); Check(read().left_trigger == 0, "first release neutral");
      rmb(true); Check(read().left_trigger == second, "second held pressure");
      physical.left_trigger = 210;
      Check(read().left_trigger == (clicks ? 210 : 255), "gesture retains max merge");
      physical = {};
      down(rex::VirtualKey::kZ); Check(read().left_trigger == 255, "Z remains full during RMB gesture");
      up(rex::VirtualKey::kZ); Check(read().left_trigger == second, "releasing Z restores held RMB pressure");
      down(rex::VirtualKey::kZ); rmb(false);
      Check(read().left_trigger == 255, "RMB release retains held Z");
      up(rex::VirtualKey::kZ); Check(read().left_trigger == 0, "all released neutral");
      rmb(true); Check(read().left_trigger == 255, "third press starts full");
      rmb(false); rmb(true); Check(read().left_trigger == second, "fourth press forms fresh pair");
      if (clicks && interval == "250") {
        std::this_thread::sleep_for(300ms);
        Check(read().left_trigger == 128, "second press remains partial past click window");
        rmb(false); rmb(true); rmb(false);
        std::this_thread::sleep_for(300ms);
        rmb(true); Check(read().left_trigger == 255, "expired quick tap does not rearm partial");
      }
      rmb(false);
      event(rex::InputEvent::Type::kFocusLost); event(rex::InputEvent::Type::kFocusGained);
      if (clicks && interval == "1000") {
        rmb(true); rmb(false);
        std::this_thread::sleep_for(350ms);
        rmb(true); Check(read().left_trigger == 128, "custom window accepts a pair beyond 250 ms");
        rmb(false);
      }
      pair(); Check(read().left_trigger == second, "partial before focus reset");
      event(rex::InputEvent::Type::kFocusLost);
      Check(read().left_trigger == 0, "blur clears held RMB");
      rmb(true);
      event(rex::InputEvent::Type::kFocusGained);
      rmb(true); Check(read().left_trigger == 255, "no history after refocus");
      rmb(false); in.SetInputCaptured(false); in.SetInputCaptured(true);
      pair(); Check(read().left_trigger == second, "partial before capture reset");
      in.SetInputCaptured(false); in.SetInputCaptured(true);
      Check(read().left_trigger == 255, "capture reset clears latch");
      rmb(false); pair(); Check(read().left_trigger == second, "partial before pointer reset");
      in.SetPointerMode(rex::PointerMode::kLocked);
      in.SetPointerMode(rex::PointerMode::kFree);
      Check(read().left_trigger == 255, "F2 pointer path clears latch");
      rmb(false); pair(); Check(read().left_trigger == second, "partial before UI block");
      in.AcquireUIBlock(); in.AcquireUIBlock();
      rmb(false); pair(); Check(read().left_trigger == 0, "clicks during UI block are not delivered");
      in.ReleaseUIBlock(); Check(read().left_trigger == 0, "nested block stays neutral");
      in.ReleaseUIBlock(); Check(read().left_trigger == 255, "UI unblock cannot replay a partial press");
      rmb(false); rmb(true); Check(read().left_trigger == 255, "blocked clicks leave no history");
      rmb(false);
    }
    std::printf("PASS input: %u checks, enabled=%d style=%s key=%s window=%s\n", checks, enabled,
                style.c_str(), key.c_str(), interval.c_str());
    return rex::Ok();
    } catch (const std::exception& e) {
      std::fprintf(stderr, "FAIL after %u checks: %s\n", checks, e.what());
      return rex::Err(rex::ErrorCategory::kRuntime, e.what());
    }
  }
 private:
  Provider provider;
};
}
int main(int argc, char** argv) {
  try {
    Test test;
    std::vector<std::string> options{"--app.root=input02f-headless", "--ui.driver=none",
        "--hid.drivers=input02f_test", "--hid.shared_pads=true", "--hid.mnk_mode=true", "--hid.keybind_left_trigger=Z,RMB"};
    for (int i = 1; i < argc; ++i) options.emplace_back(argv[i]);
    const auto result = test.Init(rex::CLIArgList::Parse(options));
    const int code = test.Shutdown();
    if (!result) { std::fprintf(stderr, "FAIL: %s\n", result.error().GetDescription().c_str()); return 1; }
    return code;
  } catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
