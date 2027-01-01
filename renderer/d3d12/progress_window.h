// SPDX-License-Identifier: GPL-3.0-only
// Says how far the shaders are that are made before the title starts. The window of the game has
// nothing to show by then. It has a thread of its own, as the one of the game is busy.
#pragma once

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <thread>

class ProgressWindow {
public:
  ~ProgressWindow() { Close(); }
  void Show(HWND over, uint32_t done, uint32_t total) {
    done_ = done;
    total_ = total;
    if (!thread_.joinable())
      thread_ = std::thread([this, over] { Run(over); });
  }
  void Close() {
    if (!thread_.joinable())
      return;
    close_ = true;
    thread_.join();
    close_ = false;
  }

private:
  static constexpr wchar_t kClass[] = L"IronManProgress";
  static LRESULT CALLBACK Handle(HWND window, UINT message, WPARAM wide, LPARAM low) {
    auto *self = reinterpret_cast<ProgressWindow *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_CREATE:
      SetWindowLongPtrW(window, GWLP_USERDATA,
                        LONG_PTR(reinterpret_cast<CREATESTRUCTW *>(low)->lpCreateParams));
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_CLOSE:
      return 0;  // It ends by itself.
    case WM_PAINT:
      if (self) {
        self->Paint(window);
        return 0;
      }
      break;
    }
    return DefWindowProcW(window, message, wide, low);
  }
  void Paint(HWND window) {
    PAINTSTRUCT paint;
    const HDC screen = BeginPaint(window, &paint);
    RECT all;
    GetClientRect(window, &all);
    const HDC to = CreateCompatibleDC(screen);
    const HBITMAP picture = CreateCompatibleBitmap(screen, all.right, all.bottom);
    const auto old_picture = SelectObject(to, picture);
    const auto fill = [&](const RECT &part, COLORREF color) {
      const HBRUSH brush = CreateSolidBrush(color);
      FillRect(to, &part, brush);
      DeleteObject(brush);
    };
    const auto at = [&](int value) { return MulDiv(value, int(dpi_), 96); };
    const auto text = [&](const wchar_t *words, int size, int weight, int top, COLORREF color) {
      const HFONT font = CreateFontW(-at(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                     CLEARTYPE_QUALITY, 0, L"Segoe UI");
      const auto old = SelectObject(to, font);
      SetTextColor(to, color);
      RECT place{at(24), at(top), all.right - at(24), at(top) + at(size) * 2};
      DrawTextW(to, words, -1, &place, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
      SelectObject(to, old);
      DeleteObject(font);
    };
    const uint32_t total = std::max(1u, total_.load()), done = std::min(done_.load(), total);
    fill(all, RGB(18, 20, 24));
    SetBkMode(to, TRANSPARENT);
    wchar_t count[64];
    std::swprintf(count, std::size(count), L"%u of %u", done, total);
    text(L"Preparing shaders", 20, FW_SEMIBOLD, 18, RGB(240, 240, 240));
    text(L"This only happens on the first start and after updates.", 13, FW_NORMAL, 50,
         RGB(170, 174, 180));
    RECT bar{at(24), at(84), all.right - at(24), at(92)};
    fill(bar, RGB(48, 52, 60));
    bar.right = bar.left + MulDiv(bar.right - bar.left, int(done), int(total));
    fill(bar, RGB(232, 176, 48));
    text(count, 13, FW_NORMAL, 102, RGB(170, 174, 180));
    BitBlt(screen, 0, 0, all.right, all.bottom, to, 0, 0, SRCCOPY);
    SelectObject(to, old_picture);
    DeleteObject(picture);
    DeleteDC(to);
    EndPaint(window, &paint);
  }
  void Run(HWND over) {
    const HINSTANCE module = GetModuleHandleW(nullptr);
    WNDCLASSW kind{};
    kind.lpfnWndProc = &Handle;
    kind.hInstance = module;
    kind.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // The arrow.
    kind.lpszClassName = kClass;
    RegisterClassW(&kind);
    dpi_ = std::max(96u, GetDpiForWindow(over));
    RECT place{};
    if (!GetWindowRect(over, &place) || place.right <= place.left)
      place = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    const int width = MulDiv(440, int(dpi_), 96), height = MulDiv(140, int(dpi_), 96);
    const HWND window = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Iron Man", WS_POPUP,
        (place.left + place.right - width) / 2, (place.top + place.bottom - height) / 2, width,
        height, nullptr, nullptr, module, this);
    if (window)
      ShowWindow(window, SW_SHOWNOACTIVATE);
    while (!close_) {
      MSG message;
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
      if (window)
        InvalidateRect(window, nullptr, FALSE);
      Sleep(33);
    }
    if (window)
      DestroyWindow(window);
    UnregisterClassW(kClass, module);
  }
  std::thread thread_;
  std::atomic<bool> close_{false};
  std::atomic<uint32_t> done_{0}, total_{0};
  UINT dpi_ = 96;
};
