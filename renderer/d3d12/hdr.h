// SPDX-License-Identifier: GPL-3.0-only
// What the display of a window can do with HDR, and the shader that gives it a picture for that.
#pragma once

#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <cwchar>
#include <vector>

namespace ironman::d3d12 {

struct DisplayHdr {
  bool possible = false;  // The display has it,
  bool on = false;        // and it is on in Windows.
  float most = 0;         // The brightest it gets, in nits, or 0.
};

// Windows also counts displays that only have more colors, so those are told apart.
inline DisplayHdr ReadDisplayHdr(HWND window) {
  DisplayHdr out;
  MONITORINFOEXW monitor{};
  monitor.cbSize = sizeof(monitor);
  const HMONITOR handle = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
  if (!GetMonitorInfoW(handle, &monitor)) return out;

  UINT32 path_count = 0, mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
    return out;
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(),
                         nullptr) != ERROR_SUCCESS)
    return out;
  paths.resize(path_count);
  for (const auto& path : paths) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name), path.sourceInfo.adapterId,
                   path.sourceInfo.id};
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS ||
        std::wcscmp(name.viewGdiDeviceName, monitor.szDevice) != 0)
      continue;
    // DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2, which older SDKs do not have. Windows has it from
    // version 24H2 on.
    struct {
      DISPLAYCONFIG_DEVICE_INFO_HEADER header;
      UINT32 flags, encoding, bits, mode;
    } newer{};
    newer.header = {DISPLAYCONFIG_DEVICE_INFO_TYPE(15), sizeof(newer), path.targetInfo.adapterId,
                    path.targetInfo.id};
    if (DisplayConfigGetDeviceInfo(&newer.header) == ERROR_SUCCESS) {
      out.possible |= (newer.flags >> 4 & 1) != 0;  // highDynamicRangeSupported
      out.on |= newer.mode == 2;                    // DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR
      continue;
    }
    // DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO.
    struct {
      DISPLAYCONFIG_DEVICE_INFO_HEADER header;
      UINT32 flags, encoding, bits;
    } older{};
    older.header = {DISPLAYCONFIG_DEVICE_INFO_TYPE(9), sizeof(older), path.targetInfo.adapterId,
                    path.targetInfo.id};
    if (DisplayConfigGetDeviceInfo(&older.header) == ERROR_SUCCESS) {
      const bool only_colors = (older.flags >> 2 & 1) != 0;  // wideColorEnforced
      out.possible |= (older.flags & 1) && !only_colors;
      out.on |= (older.flags >> 1 & 1) && !only_colors;
    }
  }
  if (!out.possible) return out;

  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return out;
  Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
  for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    for (UINT k = 0; adapter->EnumOutputs(k, output.ReleaseAndGetAddressOf()) == S_OK; ++k) {
      Microsoft::WRL::ComPtr<IDXGIOutput6> newer;
      DXGI_OUTPUT_DESC1 desc{};
      if (SUCCEEDED(output.As(&newer)) && SUCCEEDED(newer->GetDesc1(&desc)) &&
          desc.Monitor == handle)
        out.most = desc.MaxLuminance;
    }
  }
  return out;
}

// From light in the colors of an SDR display, in nits, to an HDR10 signal.
inline constexpr char kHdrSignal[] = R"hlsl(
float3 HdrSignal(float3 nits) {
  // BT.709 to BT.2020.
  float3 wide = float3(dot(nits, float3(0.627404, 0.329283, 0.043313)),
                       dot(nits, float3(0.069097, 0.919540, 0.011362)),
                       dot(nits, float3(0.016391, 0.088013, 0.895595)));
  float3 y = pow(saturate(wide / 10000.0), 0.1593017578125);
  return pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375);
}
)hlsl";

// The title draws for a display without HDR, with 8 bits and nothing above white, and the HUD
// into the same picture. `scene` is that picture before the HUD. What differs from it is the
// HUD, which has a brightness of its own. What is close to white in the scene gets brighter than
// white, up to what the display can do.
// Where the scene was drawn for HDR, `scene` has all of its light and half of each number, see
// wide_scene.h, and nothing of that has to be made up.
inline constexpr char kHdrPS[] = R"hlsl(
Texture2D<float4> scene : register(t2);

float Largest(float3 color) { return max(color.r, max(color.g, color.b)); }

// With 8 bits, the steps near white would be easy to see once they are spread that far. So how
// much brighter something gets comes from the mean of what is about the same around it.
float3 Smoothed(float2 position, float3 center) {
  float2 ratio = source_size / output_rect.zw;
  int2 middle = int2((position - output_rect.xy) * ratio);
  int2 limit = int2(source_size) - 1;
  float3 sum = center;
  float count = 1;
  [loop] for (int i = 1; i <= 16; ++i) {
    float turn = i * 2.39996, away = 2.5 * sqrt(float(i));
    int2 at = clamp(middle + int2(round(float2(cos(turn), sin(turn)) * away)), 0, limit);
    float3 beside = scene.Load(int3(at, 0)).rgb;
    if (Largest(abs(beside - center)) < 3.5 / 255.0) {
      sum += beside;
      count += 1;
    }
  }
  return sum / count;
}

// How much brighter dark parts get, by how bright they are, so that their color stays.
float DarkParts(float gray) {
  const float kDark = 0.18;
  if (gray >= kDark || gray <= 0)
    return 1;
  float power = lerp(exp2((0.5 - shadows) * 1.4), 1.0, smoothstep(0.0, kDark, gray));
  return min(8.0, pow(gray / kDark, power - 1.0));
}

float4 Finished(float3 nits, float2 position) {
  nits *= min(1.0, peak_nits / max(Largest(nits), 0.001));
  // Less than one step of the 10 bits, so that no edge shows in a sky.
  float dither = frac(52.9829189 * frac(dot(position, float2(0.06711056, 0.00583715)))) - 0.5;
  return float4(saturate(HdrSignal(nits) + dither / 1023.0), 1);
}

float4 main(float4 position : SV_Position) : SV_Target {
  float4 color = SampleSource(source, position.xy);
  float3 shown = Display(color);
  float hud = 1, factor = 1;
  if (scene_known == 2) {
    float3 full = SampleSource(scene, position.xy).rgb * 2;
    float3 under = Display(float4(saturate(full), 1));
    float change = Largest(abs(shown - under));
    hud = smoothstep(0.02, 0.2, change);
    // The title only says what a display shows up to white. The rest goes on from there, with
    // the same color.
    float above = max(1.0, Largest(full));
    float3 light = pow(saturate(Display(float4(full / above, 1))), 2.2) * pow(above, 2.2);
    light *= DarkParts(dot(light, float3(0.2126, 0.7152, 0.0722)));
    // The brightest that there can be comes to what the display can do, and the rest bends less.
    const float kMost = 4.595;  // 2 to the 2.2.
    float room = max(1.0, peak_nits / paper_nits), bright = Largest(light);
    float knee = min(1.0, 0.75 * room);
    if (room < kMost && bright > knee) {
      float way = saturate((bright - knee) / (kMost - knee));
      float bent = knee + (room - knee) * (1 - pow(1 - way, (kMost - knee) / (room - knee)));
      light *= bent / bright;
    }
    // Where something was drawn on it, the picture is the finished one, however little that
    // changed. It is only as bright as the scene is there until it is clearly the HUD.
    float3 drawn = pow(saturate(shown), 2.2);
    float gain = (Largest(light) + 0.001) / (pow(saturate(Largest(under)), 2.2) + 0.001);
    light = lerp(light, drawn * gain, smoothstep(0.006, 0.02, change));
    return Finished(lerp(light * paper_nits, drawn * hud_nits, hud), position.xy);
  }
  if (scene_known != 0) {
    float4 before = SampleSource(scene, position.xy);
    float3 under = Display(before);
    hud = smoothstep(0.02, 0.2, Largest(abs(shown - under)));
    float3 bright = under;
    if (Largest(under) > 0.72)
      bright = Display(float4(Smoothed(position.xy, before.rgb), before.a));
    factor = DarkParts(dot(pow(saturate(under), 2.2), float3(0.2126, 0.7152, 0.0722)));
    float most = pow(saturate(Largest(bright)), 2.2);
    float above = saturate(most * 2.0 - 1.0);
    factor *= 1.0 + (max(1.0, peak_nits / paper_nits) - 1.0) * above * above * above /
                        max(most, 0.01);
  }
  float3 nits = pow(saturate(shown), 2.2) * lerp(paper_nits * factor, hud_nits, hud);
  return Finished(nits, position.xy);
}
)hlsl";

}  // namespace ironman::d3d12
