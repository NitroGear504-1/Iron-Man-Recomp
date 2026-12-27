// SPDX-License-Identifier: GPL-3.0-only
#include "suit_converter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace ironman {
namespace {

using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;

[[noreturn]] void Bad(const std::string& what) { throw std::runtime_error(what); }

View Part(View data, size_t at, size_t size) {
  if (at > data.size() || size > data.size() - at) Bad("the package is cut short");
  return data.subspan(at, size);
}
uint32_t U32(View data, size_t at) {
  const View b = Part(data, at, 4);
  return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
}
uint16_t U16(View data, size_t at) {
  const View b = Part(data, at, 2);
  return uint16_t(b[0] << 8 | b[1]);
}
float F32(View data, size_t at) { return std::bit_cast<float>(U32(data, at)); }
void Put32(Bytes& to, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) to.push_back(uint8_t(value >> shift));
}
void Put32(Bytes& to, std::initializer_list<uint32_t> values) {
  for (const uint32_t value : values) Put32(to, value);
}
void PutFloat(Bytes& to, double value) { Put32(to, std::bit_cast<uint32_t>(float(value))); }
void Append(Bytes& to, View from) { to.insert(to.end(), from.begin(), from.end()); }
void Pad(Bytes& to, size_t alignment) {
  to.resize((to.size() + alignment - 1) / alignment * alignment);
}
Bytes Copy(View from) { return {from.begin(), from.end()}; }

// ---- Packages ----------------------------------------------------------------

struct Section {
  std::array<uint32_t, 7> words{};
  size_t at() const { return words[1]; }
  size_t size() const { return words[2]; }
};
struct Entry {
  std::string name;
  size_t at = 0, size = 0;
  uint32_t type = 0;
};
struct Package {
  View data;
  std::vector<Section> sections;
  std::map<uint32_t, std::string> names;
  struct Items {
    size_t section = 0, table = 0;
    uint32_t count = 0;
  };
  std::vector<Items> items;
  std::vector<Entry> entries;

  explicit Package(View bytes) : data(bytes) {
    const uint32_t count = U32(data, 0x1c);
    if (count < 2 || count > 64) Bad("not a package of this game");
    for (uint32_t i = 0; i < count; ++i) {
      Section section;
      for (size_t k = 0; k < 7; ++k) section.words[k] = U32(data, 0x20 + 28 * i + 4 * k);
      Part(data, section.at(), section.size());
      sections.push_back(section);
    }
    const size_t base = sections[0].at();
    const uint32_t name_count = U32(data, base);
    if (name_count > 100000) Bad("not a package of this game");
    for (uint32_t i = 0; i < name_count; ++i)
      names[U32(data, base + 4 + 8 * i)] = Text(base + U32(data, base + 8 + 8 * i));
    for (size_t i = 0; i + 1 < sections.size(); ++i) {
      const uint32_t kind = sections[i].words[3] >> 16;
      if (kind != 9 && kind != 10 && kind != 16) continue;
      const size_t table = sections[i + 1].at();
      const uint32_t first = U32(data, table + 4), entry_count = U32(data, table + 8);
      if (entry_count > 100000) Bad("not a package of this game");
      items.push_back({i, table, entry_count});
      for (uint32_t k = 0; k < entry_count; ++k) {
        const size_t at = table + 16 + 20 * size_t(k);
        Entry entry;
        if (const auto name = names.find(first + k); name != names.end()) entry.name = name->second;
        entry.at = sections[i].at() + U32(data, at);
        entry.size = U32(data, at + 4);
        entry.type = U32(data, at + 8);
        Part(data, entry.at, entry.size);
        entries.push_back(std::move(entry));
      }
    }
  }

private:
  std::string Text(size_t at) const {
    const View rest = Part(data, at, data.size() - std::min(at, data.size()));
    const auto end = std::find(rest.begin(), rest.end(), uint8_t(0));
    if (end == rest.end()) Bad("the package is cut short");
    return {rest.begin(), end};
  }
};

std::string Replace(std::string text, std::string_view from, std::string_view to) {
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
    text.replace(at, from.size(), to);
  return text;
}

// ---- LZF, the compression of textures in Xbox 360 packages --------------------

Bytes Compress(const Bytes& in) {
  const int64_t size = int64_t(in.size());
  // The last place of each group of three bytes, plus one.
  const auto last = std::make_unique<uint32_t[]>(size_t(1) << 24);
  const auto group = [&](int64_t i) -> uint32_t& {
    return last[uint32_t(in[size_t(i)]) << 16 | uint32_t(in[size_t(i) + 1]) << 8 |
                in[size_t(i) + 2]];
  };
  Bytes out;
  out.reserve(in.size() / 2);
  int64_t i = 0, literal = 0;
  const auto flush = [&](int64_t end) {
    while (literal < end) {
      const int64_t run = std::min<int64_t>(32, end - literal);
      out.push_back(uint8_t(run - 1));
      out.insert(out.end(), in.begin() + literal, in.begin() + literal + run);
      literal += run;
    }
  };
  while (i + 2 < size) {
    const int64_t from = int64_t(group(i)) - 1;
    group(i) = uint32_t(i + 1);
    if (from < 0 || i - from > 8192) {
      ++i;
      continue;
    }
    int64_t length = 3;
    while (length < 264 && i + length < size && in[size_t(from + length)] == in[size_t(i + length)])
      ++length;
    flush(i);
    const int64_t distance = i - from - 1, code = length - 2;
    if (code < 7) {
      out.push_back(uint8_t(code << 5 | distance >> 8));
    } else {
      out.push_back(uint8_t(7 << 5 | distance >> 8));
      out.push_back(uint8_t(code - 7));
    }
    out.push_back(uint8_t(distance & 255));
    for (int64_t k = i + 1; k < std::min(i + length, size - 2); ++k) group(k) = uint32_t(k + 1);
    i += length;
    literal = i;
  }
  flush(size);
  return out;
}

// ---- Textures -----------------------------------------------------------------

// Where the title's hardware keeps block x, y of a texture `pitch` blocks wide.
size_t TiledOffset(uint32_t x, uint32_t y, uint32_t pitch, uint32_t log_bytes) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * (((pitch + 31) & ~31u) >> 5)) << (log_bytes + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log_bytes;
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log_bytes)) + ((y & 1) << 4);
  return ((offset & ~0x1FFu) << 3) + ((offset & 0x1C0) << 2) + (offset & 0x3F) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

struct Level {
  uint32_t width, at, blocks, x, y, pitch;
};
std::vector<Level> Levels(uint32_t width, uint32_t block_bytes, size_t& total) {
  std::vector<Level> levels;
  uint32_t at = 0, w = width;
  for (; w > 16; w /= 2) {
    const uint32_t blocks = w / 4, pitch = std::max(blocks, 32u);
    levels.push_back({w, at, blocks, 0, 0, pitch});
    at += (pitch * pitch * block_bytes + 4095) & ~4095u;
  }
  // The small levels share one tile.
  for (; w >= 1; w /= 2) {
    const uint32_t x = w == 16 ? 4 : w == 8 ? 2 : w == 4 ? 1 : 0, y = w == 2 ? 2 : w == 1 ? 1 : 0;
    levels.push_back({w, at, std::max(1u, w / 4), x, y, 32});
  }
  total = at + ((32 * 32 * block_bytes + 4095) & ~4095u);
  return levels;
}

// One channel of a block of 4x4 texels, as BC4.
void EncodeChannel(const std::array<uint8_t, 16>& texels, uint8_t* out) {
  const int high = *std::max_element(texels.begin(), texels.end());
  const int low = *std::min_element(texels.begin(), texels.end());
  std::array<double, 8> steps{double(high), double(low)};
  for (int k = 1; k < 7; ++k) steps[size_t(k) + 1] = ((7 - k) * double(high) + k * double(low)) / 7;
  uint64_t bits = 0;
  for (size_t i = 0; i < 16 && high != low; ++i) {
    size_t best = 0;
    for (size_t k = 1; k < 8; ++k)
      if (std::abs(texels[i] - steps[k]) < std::abs(texels[i] - steps[best])) best = k;
    bits |= uint64_t(best) << (3 * i);
  }
  out[0] = uint8_t(high);
  out[1] = uint8_t(low);
  for (int k = 0; k < 6; ++k) out[2 + k] = uint8_t(bits >> (8 * k));
}

// The PlayStation 3 keeps normal maps as two bytes for each texel, in Z order.
Bytes EncodeNormals(View texels, uint32_t width) {
  const auto texel = [&](uint32_t x, uint32_t y, uint32_t channel) {
    x = std::min(x, width - 1);
    y = std::min(y, width - 1);
    size_t at = 0;
    for (uint32_t k = 0; k < 12; ++k)
      at |= size_t(x >> k & 1) << (2 * k) | size_t(y >> k & 1) << (2 * k + 1);
    return texels[at * 2 + channel];
  };
  const uint32_t blocks = std::max(1u, width / 4);
  Bytes out(size_t(blocks) * blocks * 16);
  for (uint32_t by = 0; by < blocks; ++by)
    for (uint32_t bx = 0; bx < blocks; ++bx)
      for (uint32_t channel = 0; channel < 2; ++channel) {
        std::array<uint8_t, 16> block;
        for (uint32_t i = 0; i < 16; ++i)
          block[i] = texel(bx * 4 + i % 4, by * 4 + i / 4, channel);
        EncodeChannel(block, out.data() + (size_t(by) * blocks + bx) * 16 + channel * 8);
      }
  return out;
}

Bytes ConvertTexture(View source, uint32_t format, uint32_t width) {
  if (width < 4 || width > 4096 || !std::has_single_bit(width)) Bad("a texture has an unknown size");
  const uint32_t block_bytes = format == 0 ? 8 : 16, log_bytes = format == 0 ? 3 : 4;
  size_t total = 0, read = 0;
  const auto levels = Levels(width, block_bytes, total);
  Bytes out(total);
  for (const Level& level : levels) {
    Bytes linear;
    const size_t size = format == 0xc ? size_t(level.width) * level.width * 2
                                      : size_t(level.blocks) * level.blocks * block_bytes;
    const View from = Part(source, read, size);
    read += size;
    linear = format == 0xc ? EncodeNormals(from, level.width) : Copy(from);
    for (uint32_t y = 0; y < level.blocks; ++y)
      for (uint32_t x = 0; x < level.blocks; ++x) {
        const size_t to =
            level.at + TiledOffset(x + level.x, y + level.y, level.pitch, log_bytes);
        const size_t at = (size_t(y) * level.blocks + x) * block_bytes;
        if (to + block_bytes > out.size()) Bad("a texture has an unknown layout");
        for (size_t k = 0; k < block_bytes; ++k) out[to + k] = linear[at + (k ^ 1)];
      }
  }
  if (read != source.size()) Bad("a texture has an unknown size");
  return out;
}

// ---- Model --------------------------------------------------------------------

using Triangle = std::array<uint32_t, 3>;
using Bones = std::bitset<256>;

struct Vertex {
  std::array<float, 3> position{};
  std::array<int, 3> normal{};
  std::array<int, 4> tangent{};
  std::array<uint8_t, 4> weights{}, bones{};
  std::array<float, 2> uv{};
};

struct MeshParts {
  Bytes indices, vertices, index_header, vertex_header, mesh;
};

// One mesh can use 47 bones on the Xbox 360, and the PlayStation 3 model uses
// more in a single one. Whole limbs go to a second mesh, starting from the bone
// that takes the fewest triangles along.
constexpr size_t kMeshBones = 46;

std::array<std::vector<Triangle>, 2> Split(const std::vector<Triangle>& triangles,
                                           const std::vector<Vertex>& vertices) {
  std::vector<Bones> used(triangles.size());
  std::map<std::string, size_t> counts;
  Bones all;
  for (size_t i = 0; i < triangles.size(); ++i) {
    for (const uint32_t v : triangles[i])
      for (size_t k = 0; k < 4; ++k)
        if (vertices[v].weights[k]) used[i].set(vertices[v].bones[k]);
    all |= used[i];
    ++counts[used[i].to_string()];
  }
  std::vector<std::pair<Bones, size_t>> kinds;
  for (const auto& [bones, count] : counts) kinds.emplace_back(Bones(bones), count);
  std::optional<std::pair<size_t, Bones>> best;
  for (size_t seed = 0; seed < all.size(); ++seed) {
    if (!all[seed]) continue;
    Bones drop;
    drop.set(seed);
    while ((all & ~drop).count() > kMeshBones) {
      Bones around;
      for (const auto& [bones, count] : kinds)
        if ((bones & drop).any()) around |= bones;
      around &= ~drop;
      std::optional<std::pair<size_t, size_t>> next;
      for (size_t bone = 0; bone < around.size(); ++bone) {
        if (!around[bone]) continue;
        Bones with = drop;
        with.set(bone);
        size_t moved = 0;
        for (const auto& [bones, count] : kinds)
          if ((bones & with).any()) moved += count;
        if (!next || std::pair(moved, bone) < *next) next = std::pair(moved, bone);
      }
      if (!next) break;
      drop.set(next->second);
    }
    Bones second;
    size_t moved = 0;
    for (const auto& [bones, count] : kinds)
      if ((bones & drop).any()) {
        second |= bones;
        moved += count;
      }
    if ((all & ~drop).count() <= kMeshBones && second.count() <= kMeshBones &&
        (!best || moved < best->first))
      best = std::pair(moved, drop);
  }
  if (!best) Bad("the model has too many bones");
  std::array<std::vector<Triangle>, 2> meshes;
  for (size_t i = 0; i < triangles.size(); ++i)
    meshes[(used[i] & best->second).any() ? 1 : 0].push_back(triangles[i]);
  return meshes;
}

constexpr uint32_t kRestart = 65535;

std::vector<uint32_t> MakeStrips(const std::vector<Triangle>& triangles) {
  std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> edges;
  const auto key = [](uint32_t a, uint32_t b) { return uint64_t(a) << 32 | b; };
  const auto turns = [](const Triangle& t) {
    return std::array<Triangle, 3>{{t, {t[1], t[2], t[0]}, {t[2], t[0], t[1]}}};
  };
  for (uint32_t i = 0; i < triangles.size(); ++i)
    for (const Triangle& t : turns(triangles[i])) edges[key(t[0], t[1])].emplace_back(i, t[2]);
  std::vector<bool> used(triangles.size());
  std::vector<uint32_t> out;
  for (uint32_t start = 0; start < triangles.size(); ++start) {
    if (used[start]) continue;
    std::vector<uint32_t> best, best_taken;
    for (const Triangle& turn : turns(triangles[start])) {
      std::vector<uint32_t> strip(turn.begin(), turn.end()), taken{start};
      used[start] = true;
      for (;;) {
        const uint32_t x = strip[strip.size() - 2], y = strip.back();
        const auto found = edges.find(strip.size() % 2 ? key(y, x) : key(x, y));
        const std::pair<uint32_t, uint32_t>* next = nullptr;
        if (found != edges.end())
          for (const auto& candidate : found->second)
            if (!used[candidate.first]) {
              next = &candidate;
              break;
            }
        if (!next) break;
        used[next->first] = true;
        taken.push_back(next->first);
        strip.push_back(next->second);
      }
      for (const uint32_t i : taken) used[i] = false;
      if (strip.size() > best.size()) {
        best = std::move(strip);
        best_taken = std::move(taken);
      }
    }
    for (const uint32_t i : best_taken) used[i] = true;
    if (!out.empty()) out.push_back(kRestart);
    out.insert(out.end(), best.begin(), best.end());
  }
  return out;
}

uint16_t Half(float value) {
  const uint32_t bits = std::bit_cast<uint32_t>(value);
  const uint16_t sign = uint16_t(bits >> 16 & 0x8000);
  const uint32_t magnitude = bits & 0x7FFFFFFF;
  if (magnitude >= 0x47800000) return uint16_t(sign | (magnitude > 0x7F800000 ? 0x7E00 : 0x7C00));
  // Halves of the last place go to the even neighbour.
  if (magnitude < 0x38800000) {
    const double scaled = std::nearbyint(double(std::bit_cast<float>(magnitude)) * 0x1p24);
    return uint16_t(sign | uint32_t(scaled));
  }
  uint32_t half = (magnitude - 0x38000000) >> 13;
  const uint32_t rest = magnitude & 0x1FFF;
  half += rest > 0x1000 || (rest == 0x1000 && (half & 1));
  return uint16_t(sign | half);
}

MeshParts MakeMesh(const std::vector<Vertex>& vertices, std::vector<Triangle> triangles) {
  // Vertices are numbered in their old order first and then in that of the strips.
  std::set<uint32_t> kept;
  for (const Triangle& t : triangles) kept.insert(t.begin(), t.end());
  const std::vector<uint32_t> old(kept.begin(), kept.end());
  std::vector<uint32_t> number(vertices.size());
  for (uint32_t i = 0; i < old.size(); ++i) number[old[i]] = i;
  for (Triangle& t : triangles)
    for (uint32_t& v : t) v = number[v];
  std::vector<uint32_t> strips = MakeStrips(triangles);
  std::vector<uint32_t> place(old.size(), kRestart), order;
  for (uint32_t& v : strips) {
    if (v == kRestart) continue;
    if (place[v] == kRestart) {
      place[v] = uint32_t(order.size());
      order.push_back(old[v]);
    }
    v = place[v];
  }
  if (order.empty() || order.size() >= kRestart) Bad("the model has an unknown size");

  Bones used;
  used.set(0);
  for (const uint32_t v : order)
    for (size_t k = 0; k < 4; ++k)
      if (vertices[v].weights[k]) used.set(vertices[v].bones[k]);
  std::vector<uint32_t> bones;
  std::array<uint8_t, 256> index{};
  for (size_t bone = used.size(); bone-- > 0;)
    if (used[bone]) {
      index[bone] = uint8_t(bones.size());
      bones.push_back(uint32_t(bone));
    }
  if (bones.size() > kMeshBones + 1) Bad("the model has too many bones");

  MeshParts parts;
  for (const uint32_t v : strips) {
    parts.indices.push_back(uint8_t(v >> 8));
    parts.indices.push_back(uint8_t(v));
  }
  std::array<double, 3> low, high;
  low.fill(INFINITY);
  high.fill(-INFINITY);
  for (const uint32_t v : order) {
    const Vertex& vertex = vertices[v];
    for (size_t k = 0; k < 3; ++k) {
      Put32(parts.vertices, std::bit_cast<uint32_t>(vertex.position[k]));
      low[k] = std::min(low[k], double(vertex.position[k]));
      high[k] = std::max(high[k], double(vertex.position[k]));
    }
    for (size_t k = 4; k-- > 0;) parts.vertices.push_back(vertex.weights[k]);
    for (size_t k = 4; k-- > 0;)
      parts.vertices.push_back(vertex.weights[k] ? index[vertex.bones[k]]
                                                 : uint8_t(bones.size() - 1));
  }
  Pad(parts.vertices, 16);
  const uint32_t second = uint32_t(parts.vertices.size()), count = uint32_t(order.size());
  for (const uint32_t v : order) {
    const Vertex& vertex = vertices[v];
    parts.vertices.push_back(0);
    for (size_t k = 3; k-- > 0;) parts.vertices.push_back(uint8_t(vertex.normal[k]));
    for (const float value : vertex.uv) {
      const uint16_t half = Half(value);
      parts.vertices.push_back(uint8_t(half >> 8));
      parts.vertices.push_back(uint8_t(half));
    }
    parts.vertices.push_back(uint8_t(vertex.tangent[3]));
    for (size_t k = 3; k-- > 0;) parts.vertices.push_back(uint8_t(vertex.tangent[k]));
  }
  Put32(parts.index_header, {0, 4, 8, 12, 16, 1, 1, uint32_t(triangles.size()),
                             uint32_t(strips.size()), count});
  Put32(parts.vertex_header, {0, 4, 8, count, 2, 0x1801, 5, 20, 0, 0x400a, 5, 12, second});
  const uint32_t bone_bytes = 4 * uint32_t(bones.size());
  Put32(parts.mesh, {0, 0x28, 0x28 + bone_bytes, 0x2c + bone_bytes});
  double length = 0;
  for (size_t k = 0; k < 3; ++k) {
    PutFloat(parts.mesh, (low[k] + high[k]) / 2);
    length += (high[k] - low[k]) * (high[k] - low[k]);
  }
  PutFloat(parts.mesh, std::sqrt(length) / 2);
  for (const double value : low) PutFloat(parts.mesh, value);
  for (const double value : high) PutFloat(parts.mesh, value);
  for (const uint32_t bone : bones) Put32(parts.mesh, bone);
  Put32(parts.mesh, {uint32_t(bones.size()), 0});
  return parts;
}

// ---- The suit -----------------------------------------------------------------

bool EndsWith(std::string_view text, std::string_view end) { return text.ends_with(end); }

struct Source {
  const Package& package;
  std::map<std::string, const Entry*, std::less<>> parts;
  View Get(std::string_view name) const {
    const auto found = parts.find(name);
    if (found == parts.end()) Bad("the suit has no part " + std::string(name));
    return Part(package.data, found->second->at, found->second->size);
  }
};

std::array<MeshParts, 2> ConvertModel(const Source& suit) {
  const View index_data = suit.Get("@Model0_ib_gpudata"), main = suit.Get("@Model0_vb_gpumaindata"),
             extra = suit.Get("@Model0_vb_gpudata");
  std::vector<Vertex> vertices(main.size() / 28);
  if (vertices.empty() || main.size() % 28 || extra.size() != vertices.size() * 8 ||
      index_data.size() % 6)
    Bad("the model has an unknown layout");
  for (size_t i = 0; i < vertices.size(); ++i) {
    Vertex& vertex = vertices[i];
    const View from = main.subspan(i * 28, 28);
    for (size_t k = 0; k < 3; ++k) {
      vertex.position[k] = F32(from, 4 * k);
      vertex.normal[k] = from[12 + k] - 127;
    }
    for (size_t k = 0; k < 4; ++k) {
      vertex.tangent[k] = from[16 + k] - 127;
      vertex.weights[k] = from[20 + k];
      vertex.bones[k] = from[24 + k];
    }
    for (size_t k = 0; k < 2; ++k) vertex.uv[k] = F32(extra, i * 8 + 4 * k);
  }
  std::vector<Triangle> triangles(index_data.size() / 6);
  for (size_t i = 0; i < triangles.size() * 3; ++i) {
    const uint32_t v = U16(index_data, i * 2);
    if (v >= vertices.size()) Bad("the model has an unknown layout");
    triangles[i / 3][i % 3] = v;
  }
  const auto split = Split(triangles, vertices);
  return {MakeMesh(vertices, split[0]), MakeMesh(vertices, split[1])};
}

// The Havok data of both consoles differs in one byte that names the layout.
constexpr std::array<uint8_t, 8> kHavok{0x57, 0xe0, 0xe0, 0x57, 0x10, 0xc0, 0xc0, 0x10};

}  // namespace

Bytes ConvertSuit(View ps3, std::string_view name, View model, std::string_view model_name) {
  const Package from(ps3), layout(model);
  const std::string suit_prefix = "IronMan_" + std::string(name);
  const std::string model_prefix = "IronMan_" + std::string(model_name);
  Source suit{from, {}};
  for (const Entry& entry : from.entries)
    if (!entry.name.empty()) suit.parts[Replace(entry.name, suit_prefix, "@")] = &entry;
  if (!suit.parts.contains(std::string_view("@Model")))
    Bad("this is not IronMan_" + std::string(name) + ".pkg of the PlayStation 3 disc");
  const auto meshes = ConvertModel(suit);

  struct NewPart {
    Bytes data;
    uint32_t type = 0;
    size_t full_size = 0;
    std::vector<uint32_t> links;
  };
  std::vector<NewPart> parts;
  for (size_t k = 0; k < layout.entries.size(); ++k) {
    const Entry& entry = layout.entries[k];
    const View old = Part(model, entry.at, entry.size);
    const std::string key = Replace(entry.name, model_prefix, "@");
    constexpr std::string_view kSurfaces = "_StreamingSurfaces0";
    NewPart part;
    part.type = entry.type;
    if (key.starts_with("@Model0_") || key.starts_with("@Model1_")) {
      const MeshParts& mesh = meshes[key[6] == '1'];
      const std::string_view kind = std::string_view(key).substr(7);
      const Bytes* data = kind == "_ib_gpudata"   ? &mesh.indices
                          : kind == "_vb_gpudata" ? &mesh.vertices
                          : kind == "_ib"         ? &mesh.index_header
                          : kind == "_vb"         ? &mesh.vertex_header
                          : kind == "_mesh"       ? &mesh.mesh
                                                  : nullptr;
      if (!data) Bad("the Xbox 360 suit has an unknown part " + entry.name);
      part.data = *data;
    } else if (EndsWith(key, kSurfaces)) {
      const View header = suit.Get(key.substr(0, key.size() - kSurfaces.size()));
      const Bytes full = ConvertTexture(suit.Get(key), U32(header, 8), U32(header, 12));
      part.full_size = full.size();
      part.data = Compress(full);
    } else if (key == "@Model") {
      const View bounds = Part(suit.Get(key), 0xc, 0x24);
      part.data = Copy(old);
      Part(old, 0xc, 0x24);
      std::copy(bounds.begin(), bounds.end(), part.data.begin() + 0xc);
    } else {
      part.data = Copy(suit.Get(key));
      if (part.data.size() > 0x13 && old.size() > 0x13 &&
          std::equal(kHavok.begin(), kHavok.end(), part.data.begin()))
        part.data[0x12] = old[0x12];
      if (key.find("_SHD_") != key.npos && key.find('[') == key.npos && part.data.size() >= 12 &&
          U32(part.data, 8) == 0xc)
        part.data[11] = 6;  // The number of the format for two-channel normal maps.
    }
    if (!part.full_size) part.full_size = part.data.size();
    // What this part refers to stands between it and the part before.
    if (k && (entry.type & 0xff) == 0x10 && (layout.entries[k - 1].type & 0xff) == 0x10) {
      const Entry& before = layout.entries[k - 1];
      const size_t at = before.at + (before.size + 3) / 4 * 4;
      const uint32_t count = U32(model, at);
      if (count > 100000) Bad("the Xbox 360 suit has an unknown layout");
      for (uint32_t i = 0; i < count; ++i) part.links.push_back(U32(model, at + 4 + 4 * size_t(i)));
    }
    parts.push_back(std::move(part));
  }

  // The sections, with the names of the new suit.
  if (layout.names.empty() || layout.items.size() != 3 || layout.sections.size() != 9 || layout.items[0].section != 2 ||
      layout.items[1].section != 4 || layout.items[2].section != 6)
    Bad("the Xbox 360 suit has an unknown layout");
  std::array<Bytes, 9> sections;
  for (const size_t same : {size_t(1), size_t(8)})
    sections[same] = Copy(Part(model, layout.sections[same].at(), layout.sections[same].size()));
  const Section& names = layout.sections[0];
  const uint32_t name_count = uint32_t(layout.names.size());
  Bytes text;
  Put32(sections[0], name_count);
  for (const auto& [id, old] : layout.names) {
    Put32(sections[0], {id, uint32_t(4 + 8 * size_t(name_count) + text.size())});
    const std::string renamed = Replace(old, model_prefix, suit_prefix);
    text.insert(text.end(), renamed.begin(), renamed.end());
    text.push_back(0);
  }
  Append(sections[0], text);
  const size_t rest = names.at() + U32(model, names.at() + 8 * size_t(name_count)) +
                      layout.names.rbegin()->second.size() + 1;
  if (rest > names.at() + names.size()) Bad("the Xbox 360 suit has an unknown layout");
  Append(sections[0], Part(model, rest, names.at() + names.size() - rest));

  size_t next = 0;
  for (size_t group = 0; group < 3; ++group) {
    const auto& items = layout.items[group];
    const size_t alignment = group == 0 ? 0x1000 : group == 1 ? 0x800 : 16;
    Bytes& body = sections[items.section];
    Bytes table = Copy(Part(model, items.table, 16));
    for (uint32_t i = 0; i < items.count; ++i, ++next) {
      const NewPart& part = parts[next];
      if (group == 2) {
        Pad(body, 4);
        Put32(body, uint32_t(part.links.size()));
        for (const uint32_t link : part.links) Put32(body, link);
      }
      Pad(body, alignment);
      const size_t at = body.size();
      Append(body, part.data);
      // The title reads the links of the next part from here, and only from an
      // aligned place.
      const size_t end = group == 2 ? (body.size() + 3) & ~size_t(3) : body.size();
      Put32(table, {uint32_t(at), uint32_t(part.data.size()), part.type, uint32_t(part.full_size),
                    uint32_t(end)});
    }
    table.resize(12 + 20 * size_t(items.count));
    if (table.size() != layout.sections[items.section + 1].size())
      Bad("the Xbox 360 suit has an unknown layout");
    sections[items.section + 1] = std::move(table);
  }

  Bytes out = Copy(Part(model, 0, 0x8000));
  for (const size_t i : {0, 1, 3, 2, 5, 4, 7, 6, 8}) {
    Section section = layout.sections[i];
    section.words[1] = uint32_t(out.size());
    section.words[2] = uint32_t(sections[i].size());
    Bytes header;
    for (const uint32_t word : section.words) Put32(header, word);
    std::copy(header.begin(), header.end(), out.begin() + ptrdiff_t(0x20 + 28 * i));
    Append(out, sections[i]);
    Pad(out, 0x8000);
  }
  return out;
}

}  // namespace ironman
