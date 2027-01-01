// IronMan - ReXGlue Recompiled Project

#include <rex/app/title_app.h>
#include <rex/kernel/title_exit.h>
#include <rex/platform/process.h>
#include <rex/gpu/graphics_system.h>
#include <rex/apu/audio_system.h>
#include <rex/chrono.h>
#include <rex/logging/log_category.h>
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/ui/ui_system.h>

#include <cstdio>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <thread>
#include <fstream>

#include "generated/default/IronMan_init.h"
#include "keyboard_mouse_input.h"
#include "pc_menu_request.h"
#include "mouse_input_probe.h"
#include "native_camera_probe.h"
#include "native_camera_control.h"
#include "native_mouse_camera.h"
#include "added_files.h"
#include "graphics_menu.h"
#include "performance_overlay.h"
#include "portable.h"
#include "slow_frames.h"
#include "video_settings.h"
#include "warm_files.h"
#include "runtime/gameplay_replay.h"
#include "runtime/flight_steering.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "pc_menu_cursor.h"
#include "pc_community_view.h"

namespace {

rex::hid::IInputSystem* g_input = nullptr;

bool EnvironmentFlag(const char* name) {
  return rex::platform::GetEnvironmentValue(name).value_or("0") == "1";
}

}

class IronmanApp : public rex::app::TitleApp {
 public:
  IronmanApp() : TitleApp("IronMan", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    if (auto configured = TitleApp::OnConfigure(settings); !configured)
      return configured;
    return settings.Register(game_settings_);
  }

  rex::Result<void> OnInit() override {
    if (auto ready = TitleApp::OnInit(); !ready)
      return ready;
    ironman::AddVideoMenu(game_settings_, GetGraphics().GetSettings());
    return rex::Ok();
  }

  void OnRun() override {
    ironman::AddPerformanceOverlay(GetUI());
    auto gameplay_replay = ironman::replay::Start();
    // Exercise the real graceful shutdown path in unattended diagnostics. Zero
    // (the default) leaves ordinary play unlimited; this never kills a process.
    const auto duration = rex::platform::GetEnvironmentValue("IRONMAN_TEST_SECONDS").value_or("");
    int seconds = 0;
    const auto parsed = std::from_chars(duration.data(), duration.data() + duration.size(), seconds);
    if (parsed.ec != std::errc{} || parsed.ptr != duration.data() + duration.size() || seconds < 0 || seconds > 600)
      seconds = 0;
    std::jthread shutdown_timer;
    std::jthread frame_monitor;
    std::jthread slow_frames([](std::stop_token stop) { ironman::WatchSlowFrames(stop); });
    std::jthread warm_files([](std::stop_token stop) { ironman::WarmFiles(stop); });
    std::jthread keyboard_mouse;
    std::jthread mouse_probe;
    std::jthread mouse_inject;
    if (EnvironmentFlag("IRONMAN_KEYBOARD_MOUSE")) {
      g_input = &GetInput();
      REXLOG_INFO("IronMan: keyboard and mouse profile on; mnk_mode={} mnk_mouse={} shared_pads={} "
                  "sensitivity={:.2f} invert_y={}",
                  g_input->GetSettings().mnk_mode.Get() ? "true" : "false",
                  g_input->GetSettings().mnk_mouse.Get() ? "true" : "false",
                  g_input->GetSettings().shared_pads.Get() ? "true" : "false",
                  g_input->GetSettings().mnk_sensitivity.Get(),
                  g_input->GetSettings().mnk_invert_y.Get() ? "true" : "false");
      if (EnvironmentFlag("IRONMAN_NATIVE_CAMERA")) {
        // The native camera path turns the camera transform itself, so the
        // title stick curve and its sampling rate are not part of the look
        // path. The axis path stays available as the fallback.
        const auto sensitivity = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_MOUSE_SENSITIVITY");
        float scale = 1.0f;
        if (!sensitivity.value_or("").empty()) {
          const float parsed = std::strtof(sensitivity->c_str(), nullptr);
          if (parsed > 0.0f) scale = parsed;
        }
        ironman::camera_control::Enable(g_input, scale,
                                        g_input->GetSettings().mnk_invert_y.Get());
      } else if (EnvironmentFlag("IRONMAN_NATIVE_MOUSE")) {
        // The native path keeps its own scale. The shared mouse scale only
        // carries the wake-up carrier in this mode, so it is not a usable
        // native sensitivity.
        const auto sensitivity = rex::platform::GetEnvironmentValue("IRONMAN_NATIVE_MOUSE_SENSITIVITY");
        float scale = 1.0f;
        if (!sensitivity.value_or("").empty()) {
          const float parsed = std::strtof(sensitivity->c_str(), nullptr);
          if (parsed > 0.0f) scale = parsed;
        }
        // The native camera path owns the mouse axis. The mouse still reaches
        // the title stick as a small carrier that follows the mouse
        // direction, because the title only reads the camera axes while the
        // right stick leaves its deadzone. The carrier is replaced by the
        // native axis at the camera boundary, so it never turns the camera.
        ironman::native_mouse::Enable(g_input, scale,
                                      g_input->GetSettings().mnk_invert_y.Get());
      }
      auto controls = std::make_shared<ironman::controls::MenuInput>(*g_input, &game_settings_);
      ironman::controls::menu_input.store(controls);
      // Startup movies precede Sidecar's first menu. Register synchronously
      // before TitleApp::OnRun starts the title. The worker owns the guard.
      ironman::controls::scene::enabled.store(true);
      controls->Edit("intro",0);
      const bool capture_at_start=g_input->GetSettings().mnk_mouse.Get();
      (void)g_input->GetSettings().mnk_mouse.Set(false);
      g_input->SetPointerMode(rex::PointerMode::kFree);
      keyboard_mouse = std::jthread([this, controls, capture_at_start,
          listener=GetUI().AddEventListener(*controls)](std::stop_token stop) {
        (void)listener;
        bool captured = capture_at_start;
        bool native_menu = true;
        bool held = false;
        bool focused = true;
        const bool force_capture = EnvironmentFlag("IRONMAN_FORCE_INPUT_CAPTURE");
#if defined(_WIN32)
        namespace pointer = ironman::controls::cursor;
        auto retry = std::chrono::steady_clock::time_point{};
        auto next_frame = retry;
        auto panel_registered = std::make_shared<std::atomic<bool>>(false);
#endif
        while (!stop.stop_requested()) {
          const bool active = controls->Active();
          if (active != native_menu) {
            native_menu = active;
            const bool lock = captured && !native_menu;
            (void)g_input->GetSettings().mnk_mouse.Set(lock);
            (void)g_input->GetState(0);
            g_input->SetPointerMode(lock ? rex::PointerMode::kLocked : rex::PointerMode::kFree);
            REXLOG_INFO("IronMan: PC menu pointer {}", active ? "free" : "restored");
          }
#if defined(_WIN32)
          const bool show = active && GetUI().IsFocused() && !GetUI().IsExclusiveInputActive();
          const bool enableChanged = pointer::enabled.exchange(show)!=show;
          const auto now = std::chrono::steady_clock::now();
          if(show && !pointer::owner.load() && now>=retry && GetUI().HasWindow()) {
            retry=now+std::chrono::milliseconds(500);
            GetUI().PostTask([ui=&GetUI()] {
              const auto native=ui->GetNativeWindow();
              if(native && native->type==rex::NativeWindow::Type::kWin32) {
                const bool ok=pointer::Attach(static_cast<HWND>(native->window));
                REXLOG_INFO("IronMan: KBM09 window cursor {}",ok?"attached":"unavailable");
                pointer::Refresh();
              }
            });
          }
          POINT position{};
          if(show && pointer::ClientPoint(position)) {
            controls->SamplePointer(float(position.x),float(position.y));
          }
          const int target=show ? controls->Hot() : 0;
          const bool changed=pointer::hot.exchange(target)!=target;
          // Animate even when the mouse is still. Keep at most one UI task
          // queued and do no cursor frame work during gameplay.
          if((enableChanged || changed || (show && now>=next_frame)) &&
             !pointer::refreshPending.exchange(true)) {
            next_frame=now+std::chrono::milliseconds(pointer::frameMs-2);
            GetUI().PostTask([] {
              pointer::Refresh();
              pointer::refreshPending.store(false);
            });
          }
          if(show && !panel_registered->load() && controls->MainMenu()) {
            panel_registered->store(true);
            GetUI().PostTask([ui=&GetUI(), weak=std::weak_ptr(controls), panel_registered] {
              ui->AddDialog(std::make_unique<ironman::controls::community::View>(
                  *ui, weak, panel_registered));
            });
          }
#endif
          const bool menu_open = native_menu || GetUI().IsExclusiveInputActive();
          if (ironman::replay::menu_owns_pointer.exchange(menu_open) != menu_open) {
            ironman::native_mouse::Reset();
            ironman::camera_control::Reset(menu_open ? "menu_opened" : "menu_closed");
          }
          const bool down = g_input->IsKeyDown(rex::VirtualKey::kF2);
          if (down && !held && !menu_open) {
            captured = !captured;
            (void)g_input->GetSettings().mnk_mouse.Set(captured);
            if (!captured) {
              (void)g_input->GetState(0);
            }
            g_input->SetPointerMode(captured ? rex::PointerMode::kLocked : rex::PointerMode::kFree);
            // A capture change must not hand the camera the motion of the
            // previous capture.
            ironman::native_mouse::Reset();
            ironman::camera_control::Reset(captured ? "f2_capture_on" : "f2_capture_off");
            REXLOG_INFO("IronMan: mouse capture {} (F2).", captured ? "on" : "off");
          }
          held = down;
          if (force_capture) {
            g_input->SetInputCaptured(true);
          }
          // The window focus decides whether the SDK keeps the pointer motion.
          // A focus change drops the cached camera axis with it.
          const bool window_focused = GetUI().IsFocused();
          if (window_focused != focused) {
            focused = window_focused;
            ironman::native_mouse::Reset();
            ironman::camera_control::Reset(focused ? "focus_gained" : "focus_lost");
            REXLOG_INFO("IronMan: window focus {}.", focused ? "gained" : "lost");
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        ironman::controls::scene::enabled.store(false);
        ironman::controls::scene::Watch(false);
        ironman::controls::scene::file.store(0);
#if defined(_WIN32)
        pointer::enabled.store(false);
        GetUI().PostTask([] { pointer::Attach(nullptr); });
#endif
      });
      if (EnvironmentFlag("IRONMAN_KEYBOARD_MOUSE_PROBE")) {
        ironman::mouse_probe::Start(g_input, &GetUI());
        mouse_probe = std::jthread([](std::stop_token stop) {
          const bool inject = EnvironmentFlag("IRONMAN_KEYBOARD_MOUSE_PROBE_INJECT");
          const bool steps = EnvironmentFlag("IRONMAN_MOUSE_INJECT_STEPS");
          // The measured phase sequence. Every phase injects a known pointer
          // move and waits for the camera sample that consumes it, so the
          // test can follow every move on its own.
          struct Step {
            const char* label;
            float dx;
            float dy;
          };
          static constexpr Step kSteps[] = {
              {"plus1", 1.0f, 0.0f},      {"plus2", 2.0f, 0.0f},
              {"plus5", 5.0f, 0.0f},      {"minus1", -1.0f, 0.0f},
              {"minus2", -2.0f, 0.0f},    {"minus5", -5.0f, 0.0f},
              {"minus5again", -5.0f, 0.0f}, {"plus3", 3.0f, 0.0f},
              {"minus3", -3.0f, 0.0f},    {"up", 0.0f, -5.0f},
              {"down", 0.0f, 5.0f},       {"diagonal", 5.0f, 5.0f},
              {"diagonalback", -5.0f, -5.0f}, {"slow10", 10.0f, 0.0f},
              {"slow10", 10.0f, 0.0f},    {"slow10", 10.0f, 0.0f},
              {"slow10", 10.0f, 0.0f},    {"slow10", 10.0f, 0.0f},
              {"slow10", 10.0f, 0.0f},    {"fast60", 60.0f, 0.0f},
          };
          static constexpr size_t kStepCount = sizeof(kSteps) / sizeof(kSteps[0]);
          float pointer_x = 0.0f;
          float pointer_y = 0.0f;
          uint64_t injected = 0;
          uint64_t step = 0;
          uint64_t cycle = 0;
          bool woke = false;
          bool drained = false;
          auto last_log = std::chrono::steady_clock::time_point{};
          while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (inject) {
              float dx = 60.0f;
              float dy = 40.0f;
              const char* label = "repeat";
              bool wait_for_sample = false;
              if (steps) {
                // The camera reads its axes while it updates, so a small move
                // keeps the pointer accumulator busy until the first camera
                // sample. The phase sequence then starts with a clean
                // accumulator and every move waits for its own sample.
                if (!woke) {
                    // The title latches its stick state when a deflection
                    // arrives while the camera samples. The wake move keeps
                    // coming until the camera reads its axes, and the motion
                    // that piles up in the meantime is dropped, so the first
                    // camera sample does not jump.
                    dx = 1.0f;
                    dy = 0.0f;
                    label = "wake";
                    if (ironman::native_mouse::AxisReadCount() > 0 ||
                        ironman::camera_control::AppliedCount() > 0) {
                        woke = true;
                        dx = 0.0f;
                        dy = 0.0f;
                    } else {
                        ironman::native_mouse::DrainPendingMotion();
                        ironman::camera_control::DrainPendingMotion();
                    }
                } else if (!drained) {
                    // The phase sequence starts when the camera axis is back at
                    // zero, so no leftover motion lands in the first phase.
                    if (ironman::camera_control::Enabled() ||
                        ironman::native_mouse::LastAxisX() == 0.0f) {
                        drained = true;
                    }
                    dx = 0.0f;
                    dy = 0.0f;
                } else {
                    dx = kSteps[step].dx;
                    dy = kSteps[step].dy;
                    label = kSteps[step].label;
                    ++step;
                    wait_for_sample = true;
                    if (step >= kStepCount) {
                        // The phase sequence runs again: the title reads its
                        // camera axes in some of its states only, so the moves
                        // repeat until the run has seen every phase.
                        step = 0;
                        ++cycle;
                        REXLOG_INFO("IronMan: mouse inject cycle={}", cycle);
                    }
                }
              }
              if (dx != 0.0f || dy != 0.0f) {
                pointer_x += dx;
                pointer_y += dy;
                rex::InputEvent event;
                event.type = rex::InputEvent::Type::kMotion;
                event.x = pointer_x;
                event.y = pointer_y;
                event.dx = dx;
                event.dy = dy;
                g_input->OnInputEvent(event);
                ++injected;
                ironman::camera_probe::InjectEvent probe_event;
                probe_event.time_us = ironman::camera_probe::NowMicroseconds();
                probe_event.label = label;
                probe_event.dx = dx;
                probe_event.dy = dy;
                ironman::camera_probe::RecordInject(probe_event);
                REXLOG_INFO("IronMan: mouse inject step={} dx={:.1f} dy={:.1f}", label,
                            static_cast<double>(dx), static_cast<double>(dy));
                if (wait_for_sample) {
                  const uint64_t before = ironman::camera_control::Enabled()
                                              ? ironman::camera_control::AppliedCount()
                                              : ironman::native_mouse::SampleCount();
                  const auto deadline =
                      std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
                  while ((ironman::camera_control::Enabled()
                              ? ironman::camera_control::AppliedCount()
                              : ironman::native_mouse::SampleCount()) == before &&
                         std::chrono::steady_clock::now() < deadline && !stop.stop_requested()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                  }
                  if ((ironman::camera_control::Enabled()
                           ? ironman::camera_control::AppliedCount()
                           : ironman::native_mouse::SampleCount()) == before) {
                    // The camera did not read the move. The motion is
                    // dropped, so it does not land in the next phase.
                    ironman::native_mouse::DrainPendingMotion();
                    ironman::camera_control::DrainPendingMotion();
                  }
                }
              }
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - last_log >= std::chrono::milliseconds(500)) {
              last_log = now;
              // The SDK motion accumulator is destructive. The native mouse
              // camera path owns it, so the probe reads its cached values.
              float motion_x = 0.0f;
              float motion_y = 0.0f;
              if (ironman::native_mouse::Enabled()) {
                motion_x = ironman::native_mouse::LastMotionX();
                motion_y = ironman::native_mouse::LastMotionY();
              } else {
                const auto motion = g_input->PeekMotion();
                motion_x = motion.dx;
                motion_y = motion.dy;
              }
              REXLOG_INFO("IronMan: mouse probe pointer_mode={} injected={} motion_dx={:.1f} "
                          "motion_dy={:.1f} guest_polls={} guest_motion_polls={} last_rx={} last_ry={}",
                          static_cast<int>(g_input->GetPointerModeToApply()), injected,
                          static_cast<double>(motion_x),
                          static_cast<double>(motion_y),
                          ironman::g_mouse_probe.guest_polls.load(std::memory_order_relaxed),
                          ironman::g_mouse_probe.guest_motion_polls.load(std::memory_order_relaxed),
                          ironman::g_mouse_probe.last_guest_rx.load(std::memory_order_relaxed),
                          ironman::g_mouse_probe.last_guest_ry.load(std::memory_order_relaxed));
            }
          }
        });
      }
    }
    if (EnvironmentFlag("IRONMAN_MOUSE_INJECT_CONTINUOUS")) {
      // The continuous injection sends the pointer moves without waiting for a
      // camera sample between them, so the input path has to carry a motion
      // that arrives faster than the camera reads it.
      const auto rate_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_RATE");
      const auto pattern_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_PATTERN");
      const auto seconds_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_SECONDS");
      const auto step_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_STEP");
      int rate = 500;
      if (!rate_text.value_or("").empty()) {
        const int parsed = std::atoi(rate_text->c_str());
        if (parsed > 0 && parsed <= 4000) rate = parsed;
      }
      int seconds = 10;
      if (!seconds_text.value_or("").empty()) {
        const int parsed = std::atoi(seconds_text->c_str());
        if (parsed > 0 && parsed <= 300) seconds = parsed;
      }
      float step = 2.0f;
      if (!step_text.value_or("").empty()) {
        const float parsed = std::strtof(step_text->c_str(), nullptr);
        if (parsed > 0.0f && parsed <= 64.0f) step = parsed;
      }
      const std::string pattern = pattern_text.value_or("horizontal");
      const auto direction_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_DIRECTION");
      const auto profile_text = rex::platform::GetEnvironmentValue("IRONMAN_MOUSE_INJECT_PROFILE");
      // A direction of -1 keeps the pattern of the injection. A direction of 0
      // to 7 sends the pointer into one of the eight directions of the plane,
      // counted from the right axis clockwise.
      int direction = -1;
      if (!direction_text.value_or("").empty()) {
        const int parsed = std::atoi(direction_text->c_str());
        if (parsed >= 0 && parsed <= 7) direction = parsed;
      }
      const std::string profile = profile_text.value_or("constant");
      mouse_inject = std::jthread([rate, seconds, step, pattern, direction, profile](std::stop_token stop) {
        // The injection starts when the character of the player is in the
        // world, so the movement is measured in the gameplay and not in the
        // title. The diagnostics report the readiness; without them the
        // injection starts at once.
        if (ironman::camera_probe::ActorEnabled()) {
          // A character of the title is updated a few times only, so the
          // readiness of the gameplay needs a character that is updated in
          // every frame. The count has to grow without a break.
          constexpr uint32_t kReadyUpdates = 120;
          constexpr uint32_t kReadyGrowth = 5;
          const auto ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
          uint32_t previous = 0;
          uint32_t growth = 0;
          bool ready = false;
          while (!stop.stop_requested() && std::chrono::steady_clock::now() < ready_deadline) {
            const uint32_t updates = ironman::camera_probe::ActorUpdateCount();
            if (updates > previous) {
              ++growth;
            } else {
              growth = 0;
            }
            if (updates >= kReadyUpdates && growth >= kReadyGrowth &&
                ironman::camera_probe::PlayerIdentityReady()) {
              ready = true;
              break;
            }
            previous = updates;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
          }
          if (!ready) {
            REXLOG_INFO("IronMan: continuous mouse inject aborted; gameplay readiness failed, updates={}",
                        ironman::camera_probe::ActorUpdateCount());
            return;
          }
          REXLOG_INFO("IronMan: continuous mouse inject ready, updates={}",
                      ironman::camera_probe::ActorUpdateCount());
        }
        const auto interval = std::chrono::microseconds(1000000 / rate);
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::seconds(seconds);
        auto next = std::chrono::steady_clock::now();
        float pointer_x = 0.0f;
        float pointer_y = 0.0f;
        uint64_t sent = 0;
        double phase = 0.0;
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
          float dx = 0.0f;
          float dy = 0.0f;
          const double angle = phase * 2.0 * 3.14159265358979;
          // The speed profile scales the pointer movement of the frame. The
          // constant profile keeps the speed, the ramp profile grows it from
          // the start of the run and the sinus profile slows it down twice
          // per run.
          float speed = 1.0f;
          if (profile != "constant") {
            const double fraction = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() /
                                   static_cast<double>(seconds);
            const double clamped = std::min(1.0, std::max(0.0, fraction));
            speed = profile == "ramp"
                        ? static_cast<float>(clamped)
                        : static_cast<float>(0.5 + 0.5 * std::sin(clamped * 2.0 * 3.14159265358979));
          }
          if (direction >= 0) {
            constexpr float kDiagonal = 0.70710678f;
            switch (direction) {
              case 0:
                dx = step;
                break;
              case 1:
                dx = step * kDiagonal;
                dy = step * kDiagonal;
                break;
              case 2:
                dy = step;
                break;
              case 3:
                dx = -step * kDiagonal;
                dy = step * kDiagonal;
                break;
              case 4:
                dx = -step;
                break;
              case 5:
                dx = -step * kDiagonal;
                dy = -step * kDiagonal;
                break;
              case 6:
                dy = -step;
                break;
              default:
                dx = step * kDiagonal;
                dy = -step * kDiagonal;
                break;
            }
            dx *= speed;
            dy *= speed;
          } else if (pattern == "horizontal") {
            dx = step * speed;
          } else if (pattern == "vertical") {
            dy = step;
          } else if (pattern == "diagonal") {
            dx = step;
            dy = step;
          } else if (pattern == "circle") {
            dx = step * static_cast<float>(std::cos(angle));
            dy = step * static_cast<float>(std::sin(angle));
          } else if (pattern == "eight") {
            dx = step * static_cast<float>(std::sin(angle));
            dy = step * static_cast<float>(std::sin(2.0 * angle));
          } else if (pattern == "reverse") {
            const float sign = ((sent / 10) % 2) == 0 ? 1.0f : -1.0f;
            dx = step * sign;
          } else if (pattern == "alternating") {
            if ((sent % 2) == 0) {
              dx = step;
            } else {
              dy = step;
            }
          } else {
            dx = step;
          }
          pointer_x += dx;
          pointer_y += dy;
          rex::InputEvent event;
          event.type = rex::InputEvent::Type::kMotion;
          event.x = pointer_x;
          event.y = pointer_y;
          event.dx = dx;
          event.dy = dy;
          g_input->OnInputEvent(event);
          ironman::mouse_probe::InjectedEvent injected_event;
          injected_event.time_us = ironman::mouse_probe::NowMicroseconds();
          injected_event.dx = dx;
          injected_event.dy = dy;
          ironman::mouse_probe::RecordInjected(injected_event);
          {
            // Every continuous event is written to the camera probe, so a
            // test can measure the rate of the injection and the pointer
            // movement that it produced.
            ironman::camera_probe::InjectEvent probe_event;
            probe_event.time_us = ironman::camera_probe::NowMicroseconds();
            probe_event.label = "continuous";
            probe_event.dx = dx;
            probe_event.dy = dy;
            ironman::camera_probe::RecordInject(probe_event);
          }
          ++sent;
          phase += 1.0 / static_cast<double>(rate);
          next += interval;
          const auto now = std::chrono::steady_clock::now();
          if (next > now) {
            std::this_thread::sleep_until(next);
          } else {
            next = now;
          }
        }
        REXLOG_INFO("IronMan: continuous mouse inject finished pattern={} events={}", pattern, sent);
      });
    }
    if (rex::platform::GetEnvironmentValue("IRONMAN_GPU_PROFILE").value_or("") == "1") {
      frame_monitor = std::jthread([this](std::stop_token stop) {
        auto last = std::chrono::steady_clock::now();
        auto last_guest_ticks = rex::Clock::QueryGuestTickCount();
        auto last_guest_frequency = rex::Clock::GetGuestTickFrequency();
        while (!stop.stop_requested()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
          const auto now = std::chrono::steady_clock::now();
          if (!stop.stop_requested() && now - last >= std::chrono::seconds(1)) {
            const double wall_seconds = std::chrono::duration<double>(now - last).count();
            const auto guest_ticks = rex::Clock::QueryGuestTickCount();
            const auto guest_frequency = rex::Clock::GetGuestTickFrequency();
            const double clock_ratio = guest_frequency && guest_frequency == last_guest_frequency && guest_ticks >= last_guest_ticks
                ? static_cast<double>(guest_ticks - last_guest_ticks) / guest_frequency / wall_seconds : 0.0;
            last_guest_ticks = guest_ticks;
            last_guest_frequency = guest_frequency;
            last = now;
            const auto stats = GetGraphics().GetFrameStats();
            REXGPU_INFO("IRONMAN_FRAMES title_frames={} recent_fps={:.2f} frame_time_ms={:.2f}",
                        stats.frame_count, stats.fps, stats.frame_time_ms);
            const auto audio = GetAudio().GetStats();
            REXGPU_INFO("IRONMAN_AUDIO streams={} queued_frames={} underruns={} queue_latency_us={}",
                        audio.open_streams, audio.queued_frames, audio.underruns, audio.latency_us);
            REXGPU_INFO("IRONMAN_CLOCK guest_seconds_per_host_second={:.6f} scalar={:.3f}",
                        clock_ratio, rex::Clock::GetGuestTimeScalar());
          }
        }
      });
    }
    if (seconds > 0) {
      shutdown_timer = std::jthread([seconds](std::stop_token stop) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!stop.stop_requested()) {
          std::fprintf(stderr, "IronMan: diagnostic timer requesting graceful shutdown.\n");
          ironman::replay::Timeout();
          rex::app::RequestShutdown(0);
        }
      });
    }
    TitleApp::OnRun();
    if (gameplay_replay.joinable()) {
      gameplay_replay.request_stop();
      gameplay_replay.join();
      ironman::replay::Finish();
    }
    frame_monitor.request_stop();
    shutdown_timer.request_stop();
    keyboard_mouse.request_stop();
    mouse_probe.request_stop();
    mouse_inject.request_stop();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    ironman::AddFiles(title.GetFileSystem());
    const auto pitch = ironman::ResolveFlightPitch(
        rex::platform::GetEnvironmentValue("IRONMAN_PC_FLIGHT_PITCH").value_or(""),
        game_settings_.flight_down_ascends.Get());
    ironman::host_flight_pitch.store(pitch, std::memory_order_relaxed);
    REXLOG_INFO("IronMan: host flight pitch {}", pitch == ironman::FlightPitch::DownAscends
                    ? "DownAscends" : "Guest");
    if (const auto dump = rex::platform::GetEnvironmentValue("IRONMAN_RDATA_DUMP"); dump && !dump->empty()) {
      // Optional local RE aid: read-only decoded image data, never the source XEX.
      std::ofstream output(*dump, std::ios::binary);
      output.write(reinterpret_cast<const char*>(title.GetMembase().GetBase() + 0x82000400u),
                   0x820C697Cu - 0x82000400u);
    }
    std::fprintf(stderr, "IronMan: XEX loaded; preparing guest entry point 0x8235D008.\n");
    std::fflush(stderr);
    return TitleApp::OnTitleLaunch(title);
  }

  ironman::GameSettings game_settings_;

  // This diagnostic host reports failures to the captured log rather than a
  // modal dialog that would block the controlled first-boot timeout.
  void ReportError(std::string_view message) override {
    rex::app::App::ReportError(message);
  }

  rex::platform::CrashReporterOptions GetCrashOptions() override {
    return {.app_name = "IronMan", .show_dialog = false};
  }

  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    std::fprintf(stderr, "IronMan: guest title exited with reason %u.\n",
                 static_cast<unsigned>(reason));
    std::fflush(stderr);
    rex::app::RequestShutdown(reason == rex::kernel::TitleExitReason::kNormalExit ? 0 : 1);
  }
};

static int IronmanEntry(const rex::CLIArgList& args) {
  // First, because the libraries read their settings as they start.
  const auto prepared = ironman::PreparePortable(args);
  if (!prepared)
    return 1;
  IronmanApp app;
  if (app.Init(*prepared) && app.LaunchTitle())
    app.Run();
  return app.Shutdown();
}

REX_DETAIL_ENTRY_POINTS(IronmanEntry)
