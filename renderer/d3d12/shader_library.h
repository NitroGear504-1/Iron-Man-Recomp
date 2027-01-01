// SPDX-License-Identifier: GPL-3.0-only
// The shaders of the title, out of its own Shaders.pkg, as it sends them to the graphics card.
// With these the pipelines of all levels are made before the first frame, see PrepareShaders.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ironman::d3d12 {

struct LibraryShader {
  std::string name;
  // Microcode with the bytes as the title has them. The vertex shader already reads the vertices
  // that the package says it is for. It is empty if that is not clear.
  std::vector<uint8_t> vertex, pixel;
  uint32_t vertex_registers = 0, pixel_registers = 0;
  // Where the pixel shader has the place of the pixel, or UINT32_MAX.
  uint32_t pixel_place = UINT32_MAX;
};

// How a draw is set up, as far as its pipeline needs that.
struct LibraryState {
  enum class Blend : uint8_t { kNone, kAlpha, kAdd, kSum, kPremultiplied };
  Blend blend = Blend::kNone;
  uint8_t mask = 15;
  bool cull_back = false, counter_clockwise = true;
  bool depth_test = true, depth_write = true, depth_target = true;
  bool not_twice = false;     // Each pixel once, by the stencil.
  bool full_size = false;     // See direct_particle in guest_driver.cpp.
};

namespace library {

inline uint32_t Read(std::span<const uint8_t> from, size_t at) {
  if (at + 4 > from.size())
    return 0;
  return uint32_t(from[at]) << 24 | uint32_t(from[at + 1]) << 16 | uint32_t(from[at + 2]) << 8 |
         from[at + 3];
}
inline void Write(std::vector<uint8_t> &to, size_t at, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    to[at + i] = uint8_t(value >> (24 - i * 8));
}
struct Element {
  uint32_t stream, offset, type, usage, index;
};
// How many words a format has, or 0 for one that no shader here reads.
inline uint32_t Words(uint32_t format) {
  switch (format) {
  case 6: case 7: case 16: case 17: case 25: case 31: case 33: case 36: return 1;
  case 26: case 32: case 34: case 37: return 2;
  case 57: return 3;
  case 35: case 38: return 4;
  default: return 0;
  }
}
// The elements of vertices that end right before a shader.
inline std::vector<Element> Elements(std::span<const uint8_t> file, size_t from, size_t shader) {
  constexpr uint8_t kEnd[8] = {0, 255, 0, 0, 255, 255, 255, 255};
  std::vector<Element> elements;
  if (shader < from + sizeof(kEnd))
    return elements;
  size_t at = shader - sizeof(kEnd);
  while (std::memcmp(&file[at], kEnd, sizeof(kEnd))) {
    if (at == from)
      return elements;
    --at;
  }
  while (at >= from + 12) {
    at -= 12;
    const uint32_t place = Read(file, at), type = Read(file, at + 4);
    if (place >> 16 > 15 || (place & 0xffff) > 255 || type < 0x100000 || type >= 0x300000)
      break;
    elements.push_back({place >> 16, (place & 0xffff) / 4, type, file[at + 9], file[at + 10]});
  }
  return elements;
}
// The microcode has no formats and no places of vertices. Direct3D of the title puts them in when
// it first draws with a vertex declaration, in this way.
inline bool BindVertices(std::vector<uint8_t> &code, std::span<const uint32_t> reads,
                         const std::vector<Element> &elements) {
  struct Fetch {
    size_t at;
    Element element;
    uint32_t words;
  };
  std::vector<Fetch> fetches;
  std::array<uint32_t, 16> stride{};
  for (const auto &e : elements) {
    const uint32_t words = Words(e.type & 63);
    if (!words)
      return false;
    stride[e.stream] = std::max(stride[e.stream], e.offset + words);
  }
  bool grouped = false;
  for (const uint32_t read : reads) {
    const auto element = std::ranges::find_if(elements, [&](const Element &e) {
      return e.usage == (read >> 12 & 15) && e.index == (read >> 16 & 15);
    });
    const size_t at = size_t(read & 0xfff) * 12;
    if (element == elements.end() || at + 12 > code.size())
      return false;
    grouped |= read >> 20 != 0;
    fetches.push_back({at, *element, Words(element->type & 63)});
  }
  for (const auto &[at, e, words] : fetches) {
    uint32_t a = Read(code, at), b = Read(code, at + 4), c = Read(code, at + 8);
    const uint32_t constant = 95 - e.stream;
    a = (a & ~(127u << 20)) | (constant / 3 | constant % 3 << 5) << 20;
    // All of a stream is read with one order of bytes, so halves can be the wrong way around.
    const bool halves = (e.type >> 6 & 3) == 1 &&
                        std::ranges::any_of(elements, [&](const Element &other) {
                          return other.stream == e.stream && (other.type >> 6 & 3) != 1;
                        });
    uint32_t swizzle = 0;
    for (uint32_t i = 0; i < 4; ++i) {
      uint32_t from = b >> i * 3 & 7;
      if (from < 4) {
        from = e.type >> (10 + from * 3) & 7;
        if (halves && from < 4)
          from ^= 1;
      }
      swizzle |= from << i * 3;
    }
    b = (b & ~(0xfffu | 63u << 16)) | swizzle | (e.type & 63) << 16;
    b |= (e.type >> 8 & 1) << 12 | (e.type >> 9 & 1) << 13;
    c = (c & ~0x7fffffffu) | stride[e.stream] | e.offset << 8;
    Write(code, at, a);
    Write(code, at + 4, b);
    Write(code, at + 8, c);
  }
  // Reads close to each other are one for the vertex cache, of at most 8 words.
  for (size_t i = 0; grouped && i < fetches.size();) {
    const auto &first = fetches[i];
    uint32_t end = first.element.offset + first.words;
    size_t next = i + 1;
    for (; next < fetches.size(); ++next) {
      const auto &[at, e, words] = fetches[next];
      const uint32_t longer = std::max(end, e.offset + words);
      if (e.stream != first.element.stream || e.offset < first.element.offset ||
          longer - first.element.offset > 8)
        break;
      end = longer;
      Write(code, at, Read(code, at) & ~(7u << 27));
      Write(code, at + 4, Read(code, at + 4) | 1u << 30);
    }
    const uint32_t ahead = next > i + 1 ? end - first.element.offset - 1 : 0;
    Write(code, first.at, (Read(code, first.at) & ~(7u << 27)) | ahead << 27);
    i = next;
  }
  return true;
}

} // namespace library

inline std::vector<LibraryShader> ReadShaderLibrary(std::span<const uint8_t> file) {
  using library::Read;
  struct Container {
    bool vertex;
    size_t at, end;
    std::vector<uint32_t> header;
    std::span<const uint8_t> code;
  };
  std::vector<Container> containers;
  for (size_t at = 0; at + 40 <= file.size();) {
    const auto *found = static_cast<const uint8_t *>(
        std::memchr(&file[at], 0x10, file.size() - 40 - at + 1));
    if (!found)
      break;
    at = size_t(found - file.data());
    if (file[at + 1] != 0x2a || file[at + 2] != 0x11 || file[at + 3] > 1) {
      ++at;
      continue;
    }
    const size_t first = Read(file, at + 4), second = Read(file, at + 8),
                 header = Read(file, at + 24);
    if (first > 65536 || second > 1 << 20 || header + 32 > first ||
        at + first + second > file.size()) {
      ++at;
      continue;
    }
    Container c{file[at + 3] == 1, at, at + first + second, {}, {}};
    for (size_t i = header; i + 4 <= first; i += 4)
      c.header.push_back(Read(file, at + i));
    if (size_t(c.header[0]) + c.header[1] <= second)
      c.code = file.subspan(at + first + c.header[0], c.header[1]);
    at = c.end;
    containers.push_back(std::move(c));
  }
  std::vector<LibraryShader> shaders;
  if (containers.empty())
    return shaders;
  // The names come before all shaders and in the same order.
  std::vector<std::string_view> names;
  const std::string_view text(reinterpret_cast<const char *>(file.data()), containers[0].at);
  constexpr std::string_view kSuffix("_FS0\0", 5);
  for (size_t at = text.find(kSuffix); at != text.npos; at = text.find(kSuffix, at + 1)) {
    size_t start = at;
    while (start && text[start - 1] > ' ' && text[start - 1] < 127)
      --start;
    names.push_back(text.substr(start, at - start));
  }
  for (size_t i = 0; i + 1 < containers.size(); i += 2) {
    const auto &vertex = containers[i], &pixel = containers[i + 1];
    if (!vertex.vertex || pixel.vertex)
      return {};
    LibraryShader shader;
    shader.pixel.assign(pixel.code.begin(), pixel.code.end());
    shader.pixel_registers = pixel.header[2] >> 8 & 255;
    shader.vertex_registers = vertex.header[2] & 255;
    if (pixel.header[2] >> 18 & 1)
      shader.pixel_place = pixel.header[3] >> 8 & 255;
    const size_t count = vertex.header[7];
    if (count && count <= 16 && 10 + count <= vertex.header.size()) {
      shader.vertex.assign(vertex.code.begin(), vertex.code.end());
      const auto elements = library::Elements(file, i ? containers[i - 1].end : 0, vertex.at);
      if (!library::BindVertices(shader.vertex,
                                 std::span(vertex.header).subspan(10, count), elements))
        shader.vertex.clear();
    }
    shaders.push_back(std::move(shader));
  }
  if (names.size() != shaders.size())
    return {};
  for (size_t i = 0; i < names.size(); ++i)
    shaders[i].name = names[i];
  return shaders;
}

// The names of the shaders that the materials in a package have. They are near its start.
inline constexpr size_t kPackageNames = 2 << 20;
inline void FindShaderNames(std::string_view package, std::unordered_set<std::string> &names) {
  const auto part = [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
  };
  for (size_t at = 0; at < package.size();) {
    size_t end = at;
    while (end < package.size() && part(package[end]))
      ++end;
    if (end - at >= 8 && end - at <= 160)
      names.emplace(package.substr(at, end - at));
    at = end + 1;
  }
}
// Whether a shader is for the whole picture or the menus and not for a material of a package.
inline bool AlwaysUsed(std::string_view name) {
  return name.starts_with("screenFx") || name.starts_with("shadow") ||
         name.starts_with("sidecar") || name.starts_with("pointLight");
}

// How the title draws with a shader. What is missing here costs a short wait the first time that
// it is drawn, and is known from then on.
inline std::vector<LibraryState> StatesOf(std::string_view name) {
  using Blend = LibraryState::Blend;
  std::vector<LibraryState> states;
  LibraryState s;
  const auto both_masks = [&] {
    for (const uint8_t mask : {uint8_t(15), uint8_t(7)}) {
      s.mask = mask;
      states.push_back(s);
    }
  };
  if (name.starts_with("DefaultShader_")) {
    // The third d after c says that it has two sides.
    const size_t c = name.find("_c");
    s.cull_back = !(c != name.npos && c + 12 < name.size() && name[c + 10] == 'd' &&
                    name[c + 11] == '1');
    s.counter_clockwise = !s.cull_back;
    both_masks();
  } else if (name.starts_with("PlaceHolder") || name.starts_with("DefaultDeco")) {
    both_masks();
  } else if (name == "terrainBlend4") {
    s.cull_back = true;
    s.counter_clockwise = false;
    both_masks();
  } else if (name.starts_with("DefaultSkyBox") || name.starts_with("WaterShader")) {
    s.cull_back = true;
    s.depth_write = false;
    for (const bool turned : {true, false}) {
      s.counter_clockwise = turned;
      states.push_back(s);
    }
  } else if (name.starts_with("uberParticleMaterialFullScreenFX")) {
    s.mask = 7;
    s.depth_write = false;
    s.not_twice = true;
    for (const bool test : {true, false}) {
      s.depth_test = test;
      states.push_back(s);
    }
  } else if (name.starts_with("uberParticle") || name.starts_with("MeshParticle")) {
    const bool adds = name.find("_a1_") != name.npos;
    const bool optimized = name.starts_with("uberParticleMaterialOptimized");
    s.depth_write = false;
    s.full_size = true;
    s.blend = !adds ? Blend::kAlpha : optimized ? Blend::kSum : Blend::kAdd;
    s.mask = adds && optimized ? 15 : 7;
    if (name.starts_with("MeshParticle")) {  // Its name does not say which.
      s.blend = Blend::kAlpha;
      states.push_back(s);
      s.blend = Blend::kAdd;
    }
    states.push_back(s);
  } else if (name.starts_with("pointLight")) {
    s.cull_back = true;
    s.blend = Blend::kSum;
    s.mask = 7;
    s.depth_write = false;
    s.counter_clockwise = false;
    s.full_size = true;
    states.push_back(s);
    s.depth_test = s.depth_target = false;
    for (const bool turned : {true, false})
      for (const bool full : {true, false}) {
        s.counter_clockwise = turned;
        s.full_size = full;
        states.push_back(s);
      }
  } else if (name.starts_with("sidecar")) {
    s.blend = Blend::kPremultiplied;
    s.depth_test = s.depth_write = s.depth_target = false;
    states.push_back(s);
  } else if (name.starts_with("screenFx") || name.starts_with("shadow")) {
    s.depth_test = s.depth_write = s.depth_target = false;
    states.push_back(s);
  }
  return states;
}

} // namespace ironman::d3d12
