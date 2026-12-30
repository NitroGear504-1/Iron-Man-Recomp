// SPDX-License-Identifier: GPL-3.0-only
#include "suit_converter.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstring>
#include <list>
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

// ---- Zlib, the compression of sections in level packages -----------------------

class Inflater {
 public:
  Inflater(View in, size_t size) : in_(in) { out_.reserve(size); }

  Bytes Run() {
    at_ = 2;  // The header of zlib.
    for (bool last = false; !last;) {
      last = Bits(1);
      const uint32_t kind = Bits(2);
      if (kind == 0) {
        Stored();
      } else if (kind == 1) {
        std::array<uint8_t, 288> lengths;
        for (size_t i = 0; i < lengths.size(); ++i)
          lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        std::array<uint8_t, 30> distances;
        distances.fill(5);
        Codes(Table(lengths), Table(distances));
      } else if (kind == 2) {
        Dynamic();
      } else {
        Bad("a compressed section is damaged");
      }
    }
    return std::move(out_);
  }

 private:
  struct Table {
    std::array<uint16_t, 16> count{};
    std::vector<uint16_t> symbols;
    explicit Table(std::span<const uint8_t> lengths) : symbols(lengths.size()) {
      for (const uint8_t length : lengths) ++count[length];
      count[0] = 0;
      std::array<uint16_t, 17> start{};
      for (size_t i = 1; i < 16; ++i) start[i + 1] = uint16_t(start[i] + count[i]);
      for (size_t i = 0; i < lengths.size(); ++i)
        if (lengths[i]) symbols[start[lengths[i]]++] = uint16_t(i);
    }
  };

  uint32_t Bits(uint32_t count) {
    while (held_ < count) {
      if (at_ >= in_.size()) Bad("a compressed section is cut short");
      bits_ |= uint32_t(in_[at_++]) << held_;
      held_ += 8;
    }
    const uint32_t value = bits_ & ((1u << count) - 1);
    bits_ >>= count;
    held_ -= count;
    return value;
  }

  uint32_t Symbol(const Table& table) {
    int code = 0, first = 0, index = 0;
    for (size_t length = 1; length < 16; ++length) {
      code |= int(Bits(1));
      const int count = table.count[length];
      if (code - count < first) return table.symbols[size_t(index + code - first)];
      index += count;
      first = (first + count) << 1;
      code <<= 1;
    }
    Bad("a compressed section is damaged");
  }

  void Stored() {
    bits_ = held_ = 0;
    const View head = Part(in_, at_, 4);
    const size_t size = head[0] | size_t(head[1]) << 8;
    Append(out_, Part(in_, at_ + 4, size));
    at_ += 4 + size;
  }

  void Dynamic() {
    const size_t literals = Bits(5) + 257, distances = Bits(5) + 1, count = Bits(4) + 4;
    constexpr std::array<uint8_t, 19> kOrder{16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                             11, 4,  12, 3, 13, 2, 14, 1, 15};
    std::array<uint8_t, 19> code_lengths{};
    for (size_t i = 0; i < count; ++i) code_lengths[kOrder[i]] = uint8_t(Bits(3));
    const Table codes(code_lengths);
    std::vector<uint8_t> lengths;
    while (lengths.size() < literals + distances) {
      const uint32_t symbol = Symbol(codes);
      if (symbol < 16) {
        lengths.push_back(uint8_t(symbol));
        continue;
      }
      if (symbol == 16 && lengths.empty()) Bad("a compressed section is damaged");
      const uint8_t value = symbol == 16 ? lengths.back() : uint8_t(0);
      const uint32_t repeat = symbol == 16 ? 3 + Bits(2) : symbol == 17 ? 3 + Bits(3) : 11 + Bits(7);
      lengths.insert(lengths.end(), repeat, value);
    }
    if (lengths.size() != literals + distances) Bad("a compressed section is damaged");
    const std::span<const uint8_t> all(lengths);
    Codes(Table(all.first(literals)), Table(all.subspan(literals)));
  }

  void Codes(const Table& literals, const Table& distances) {
    constexpr std::array<uint16_t, 29> kLength{3,  4,  5,  6,  7,  8,  9,  10,  11,  13,
                                               15, 17, 19, 23, 27, 31, 35, 43,  51,  59,
                                               67, 83, 99, 115, 131, 163, 195, 227, 258};
    constexpr std::array<uint8_t, 29> kLengthBits{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    constexpr std::array<uint16_t, 30> kDistance{
        1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    for (;;) {
      const uint32_t symbol = Symbol(literals);
      if (symbol < 256) {
        out_.push_back(uint8_t(symbol));
        continue;
      }
      if (symbol == 256) return;
      if (symbol > 285) Bad("a compressed section is damaged");
      const size_t length = kLength[symbol - 257] + Bits(kLengthBits[symbol - 257]);
      const uint32_t code = Symbol(distances);
      if (code > 29) Bad("a compressed section is damaged");
      const size_t distance = kDistance[code] + Bits(code < 4 ? 0 : code / 2 - 1);
      if (distance > out_.size()) Bad("a compressed section is damaged");
      for (size_t i = 0; i < length; ++i) out_.push_back(out_[out_.size() - distance]);
    }
  }

  View in_;
  Bytes out_;
  size_t at_ = 0;
  uint32_t bits_ = 0, held_ = 0;
};

// ---- Packages ----------------------------------------------------------------

struct Section {
  std::array<uint32_t, 7> words{};
  size_t at() const { return words[1]; }
  size_t size() const { return words[2]; }
  size_t compressed() const { return words[5]; }  // 0 when it is not.
};
struct Entry {
  std::string name;
  size_t at = 0, size = 0;  // `at` is within the section when that is compressed.
  uint32_t type = 0;
  View data;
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
  std::list<Bytes> inflated;

  Package(const Package&) = delete;
  explicit Package(View bytes) : data(bytes) {
    const uint32_t count = U32(data, 0x1c);
    if (count < 2 || count > 64) Bad("not a package of this game");
    for (uint32_t i = 0; i < count; ++i) {
      Section section;
      for (size_t k = 0; k < 7; ++k) section.words[k] = U32(data, 0x20 + 28 * i + 4 * k);
      Part(data, section.at(), section.compressed() ? section.compressed() : section.size());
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
      View body = data;
      size_t start = sections[i].at();
      if (const size_t stored = sections[i].compressed()) {
        inflated.push_back(Inflater(Part(data, start, stored), sections[i].size()).Run());
        body = inflated.back();
        start = 0;
      }
      for (uint32_t k = 0; k < entry_count; ++k) {
        const size_t at = table + 16 + 20 * size_t(k);
        Entry entry;
        if (const auto name = names.find(first + k); name != names.end()) entry.name = name->second;
        entry.at = start + U32(data, at);
        entry.size = U32(data, at + 4);
        entry.type = U32(data, at + 8);
        entry.data = Part(body, entry.at, entry.size);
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
  std::map<std::string, const Entry*, std::less<>> parts;
  View Get(std::string_view name) const {
    const auto found = parts.find(name);
    if (found == parts.end()) Bad("the suit has no part " + std::string(name));
    return found->second->data;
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

struct NewPart {
  Bytes data;
  uint32_t type = 0;
  size_t full_size = 0;
  std::vector<uint32_t> links;
};

// Where the table of the package has part `k`.
size_t TableEntry(const Package& layout, size_t k) {
  for (const auto& items : layout.items) {
    if (k < items.count) return items.table + 16 + 20 * k;
    k -= items.count;
  }
  Bad("the Xbox 360 suit has an unknown layout");
}

// What a part refers to stands between it and the part before.
std::vector<uint32_t> Links(const Package& layout, size_t k) {
  std::vector<uint32_t> links;
  if (!k || (layout.entries[k].type & 0xff) != 0x10 || (layout.entries[k - 1].type & 0xff) != 0x10)
    return links;
  const Entry& before = layout.entries[k - 1];
  const size_t at = before.at + (before.size + 3) / 4 * 4;
  const uint32_t count = U32(layout.data, at);
  if (count > 100000) Bad("the Xbox 360 suit has an unknown layout");
  for (uint32_t i = 0; i < count; ++i) links.push_back(U32(layout.data, at + 4 + 4 * size_t(i)));
  return links;
}

// The parts of one of the two meshes, or nothing for a name it does not have.
const Bytes* PartOf(const MeshParts& mesh, std::string_view kind) {
  return kind == "_ib_gpudata"   ? &mesh.indices
         : kind == "_vb_gpudata" ? &mesh.vertices
         : kind == "_ib"         ? &mesh.index_header
         : kind == "_vb"         ? &mesh.vertex_header
         : kind == "_mesh"       ? &mesh.mesh
                                 : nullptr;
}

Bytes Assemble(const Package& layout, const std::vector<NewPart>& parts,
               const std::string& model_prefix, const std::string& suit_prefix);

// The Havok data of both consoles differs in one byte that names the layout.
constexpr std::array<uint8_t, 8> kHavok{0x57, 0xe0, 0xe0, 0x57, 0x10, 0xc0, 0xc0, 0x10};

}  // namespace

Bytes ConvertSuit(View ps3, std::string_view name, View model, std::string_view model_name) {
  const Package from(ps3), layout(model);
  const std::string suit_prefix = "IronMan_" + std::string(name);
  const std::string model_prefix = "IronMan_" + std::string(model_name);
  Source suit;
  for (const Entry& entry : from.entries)
    if (!entry.name.empty()) suit.parts[Replace(entry.name, suit_prefix, "@")] = &entry;
  if (!suit.parts.contains(std::string_view("@Model")))
    Bad("this is not IronMan_" + std::string(name) + ".pkg of the PlayStation 3 disc");
  const auto meshes = ConvertModel(suit);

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
      const Bytes* data = PartOf(mesh, std::string_view(key).substr(7));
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
    part.links = Links(layout, k);
    parts.push_back(std::move(part));
  }

  return Assemble(layout, parts, model_prefix, suit_prefix);
}

namespace {

// The sections, with the names of the new suit.
Bytes Assemble(const Package& layout, const std::vector<NewPart>& parts,
               const std::string& model_prefix, const std::string& suit_prefix) {
  const View model = layout.data;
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

// ---- Havok files ---------------------------------------------------------------

void Set32(Bytes& data, size_t at, uint32_t value) {
  Part(data, at, 4);
  for (size_t k = 0; k < 4; ++k) data[at + k] = uint8_t(value >> (24 - 8 * k));
}
void SetFloat(Bytes& data, size_t at, double value) {
  Set32(data, at, std::bit_cast<uint32_t>(float(value)));
}
// The compressed animations keep their numbers in the order of a PC.
float LittleFloat(View data, size_t at) {
  return std::bit_cast<float>(std::byteswap(U32(data, at)));
}
void SetLittleFloat(Bytes& data, size_t at, double value) {
  Set32(data, at, std::byteswap(std::bit_cast<uint32_t>(float(value))));
}

constexpr std::array<uint8_t, 8> kHavokStart{0x57, 0xe0, 0xe0, 0x57, 0x10, 0xc0, 0xc0, 0x10};

// The objects of a Havok file and what their pointers point to. All places are
// those in `data`.
struct Havok {
  std::map<size_t, size_t> pointers;
  std::map<size_t, std::string> objects;

  Havok(View data, size_t start) {
    const auto section = [&](size_t index, size_t word) {
      return size_t(U32(data, start + 0x40 + 48 * index + 20 + 4 * word));
    };
    // The sections are the names of the classes, the data and the types.
    const size_t names = start + section(0, 0), body = start + section(1, 0);
    for (size_t at = section(1, 1); at + 8 <= section(1, 2); at += 8)
      Pointer(data, body, body + at, 4);
    for (size_t at = section(1, 2); at + 12 <= section(1, 3); at += 12)
      Pointer(data, body, body + at, 8);
    for (size_t at = section(1, 3); at + 12 <= section(1, 4); at += 12) {
      const uint32_t from = U32(data, body + at);
      if (from == UINT32_MAX) continue;
      std::string& name = objects[body + from];
      for (size_t c = names + U32(data, body + at + 8); Part(data, c, 1)[0]; ++c)
        name.push_back(char(data[c]));
    }
  }

  size_t Follow(size_t at) const {
    const auto found = pointers.find(at);
    if (found == pointers.end()) Bad("a Havok file has an unknown layout");
    return found->second;
  }

  static std::vector<size_t> Starts(View data) {
    std::vector<size_t> starts;
    for (auto at = data.begin();; ++at) {
      at = std::search(at, data.end(), kHavokStart.begin(), kHavokStart.end());
      if (at == data.end()) return starts;
      starts.push_back(size_t(at - data.begin()));
    }
  }

 private:
  void Pointer(View data, size_t body, size_t at, size_t target) {
    const uint32_t from = U32(data, at);
    if (from != UINT32_MAX) pointers[body + from] = body + U32(data, at + target);
  }
};

// ---- Bosses of the title as suits ---------------------------------------------
// The skeletons of the bosses name their bones like those of the suits. The boss
// keeps its shape and is only made larger or smaller, so that its hips are as
// high as those of the suit. The suit's skeleton gets the joints of the boss, and
// so does every animation: the turns of the bones stay, their lengths change.

struct Fit {
  std::string_view model;                    // Name of its model.
  std::array<std::string_view, 2> textures;  // Names of its materials.
  std::array<double, 3> glow;                // Color of its lights, or 0 to keep it.
  bool one_body;                             // See AttachToBody.
};
constexpr Fit kFits[] = {
    {"IronMonger", {"IronMonger_SHD", ""}, {}, true},
    {"TitaniumManII",
     {"TitaniumManII_Base_SHD", "TitaniumManII_Attachments_SHD"},
     {0.06, 1.0, 0.22},
     false},
};
constexpr double kFloor = -0.85;  // Of every suit.

using Vector = std::array<double, 3>;
using Rotation = std::array<Vector, 3>;  // A vector is a row on its left.

Vector Turn(const Vector& v, const Rotation& by) {
  Vector out{};
  for (size_t k = 0; k < 3; ++k)
    for (size_t c = 0; c < 3; ++c) out[k] += v[c] * by[c][k];
  return out;
}
Vector TurnBack(const Vector& v, const Rotation& by) {
  Vector out{};
  for (size_t k = 0; k < 3; ++k)
    for (size_t c = 0; c < 3; ++c) out[k] += v[c] * by[k][c];
  return out;
}
double Length(const Vector& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

struct Skeleton {
  struct Bone {
    std::string name;
    int parent = -1;
    Vector local{}, joint{};
    Rotation rotation{};
    size_t at = 0;  // Of its transform in the file.
  };
  std::vector<Bone> bones;
  std::map<std::string, size_t, std::less<>> index;

  // From an hkaSkeleton: name, parents, bones and the pose that it rests in.
  Skeleton(View data, const Havok& file, size_t object) {
    const uint32_t count = U32(data, object + 8);
    if (!count || count > 256 || U32(data, object + 16) != count || U32(data, object + 24) != count)
      Bad("a skeleton has an unknown layout");
    const size_t parents = file.Follow(object + 4), list = file.Follow(object + 12),
                 pose = file.Follow(object + 20);
    for (uint32_t i = 0; i < count; ++i) {
      Bone bone;
      bone.parent = int16_t(U16(data, parents + 2 * size_t(i)));
      if (bone.parent >= int(i)) Bad("a skeleton has an unknown layout");
      for (size_t c = file.Follow(file.Follow(list + 4 * size_t(i))); Part(data, c, 1)[0]; ++c)
        bone.name.push_back(char(data[c]));
      bone.at = pose + 48 * size_t(i);
      for (size_t k = 0; k < 3; ++k) bone.local[k] = F32(data, bone.at + 4 * k);
      const double x = F32(data, bone.at + 16), y = F32(data, bone.at + 20),
                   z = F32(data, bone.at + 24), w = F32(data, bone.at + 28);
      const Rotation own{{{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                          {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                          {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}}};
      if (bone.parent < 0) {
        bone.rotation = own;
        bone.joint = bone.local;
      } else {
        const Bone& parent = bones[size_t(bone.parent)];
        for (size_t k = 0; k < 3; ++k) bone.rotation[k] = Turn(own[k], parent.rotation);
        bone.joint = Turn(bone.local, parent.rotation);
        for (size_t k = 0; k < 3; ++k) bone.joint[k] += parent.joint[k];
      }
      index[bone.name] = i;
      bones.push_back(std::move(bone));
    }
  }

  const Vector& Joint(const std::string& name) const {
    const auto found = index.find("GAME_" + name);
    if (found == index.end()) Bad("a skeleton has no bone " + name);
    return bones[found->second].joint;
  }
};

// The skeleton of an animated model, which has more bones than its ragdoll.
std::optional<Skeleton> FindSkeleton(View data, const Havok& file) {
  for (const auto& [object, name] : file.objects) {
    if (name != "hkaSkeleton") continue;
    Skeleton skeleton(data, file, object);
    if (skeleton.index.contains("GAME_C1_Hip1") && skeleton.index.contains("GAME_L1_Latch3"))
      return skeleton;
  }
  return std::nullopt;
}
Skeleton ReadSkeleton(View data) {
  for (const size_t start : Havok::Starts(data))
    if (auto skeleton = FindSkeleton(data, Havok(data, start))) return *std::move(skeleton);
  Bad("a model has no skeleton");
}

// How the bones of the suit change, by their number.
struct Shape {
  double size = 1;
  Vector hip_from{}, hip_to{};
  std::vector<Vector> old_local, local, joint;
  std::vector<bool> fixed;           // Where effects start, always the same.
  std::vector<uint8_t> suit_bones;  // For each bone of the boss.

  Shape(const Skeleton& boss, const Skeleton& suit, double floor) {
    hip_from = boss.Joint("C1_Hip1");
    hip_to = suit.Joint("C1_Hip1");
    size = (hip_to[1] - kFloor) / (hip_from[1] - floor);
    if (!(size > 0.3 && size < 3)) Bad("a skeleton has an unknown shape");
    const auto length = [](const Skeleton& skeleton, const std::string& a, const std::string& b) {
      Vector way = skeleton.Joint(b);
      for (size_t k = 0; k < 3; ++k) way[k] -= skeleton.Joint(a)[k];
      return Length(way);
    };
    for (const Skeleton::Bone& bone : suit.bones) {
      const std::string name = bone.name.starts_with("GAME_") ? bone.name.substr(5) : bone.name;
      const auto same = boss.index.find(bone.name);
      Vector place{}, own = bone.local;
      const bool of_body = same != boss.index.end() && !name.starts_with("Root") &&
                           !name.starts_with("Character") && !name.starts_with("Grip");
      if (of_body) {
        place = Move(boss.bones[same->second].joint);
      } else {
        // Bones between two that both have, which the boss does without.
        if (name.find("_Arm2Twist") != name.npos) {
          const std::string side = name.substr(0, 2);
          const double ratio = size * length(boss, side + "_Arm2", side + "_Hand1") /
                               length(suit, side + "_Arm2", side + "_Hand1");
          for (double& value : own) value *= ratio;
        } else if (name == "C1_Spine2" || name == "C1_Spine3") {
          const double ratio =
              size * length(boss, "C1_Spine1", "C1_Spine4") / length(suit, "C1_Spine1", "C1_Spine4");
          for (double& value : own) value *= ratio;
        }
        place = own;
      }
      if (bone.parent >= 0) {
        const Rotation& turned = suit.bones[size_t(bone.parent)].rotation;
        const Vector& parent = joint[size_t(bone.parent)];
        if (of_body) {
          Vector way = place;
          for (size_t k = 0; k < 3; ++k) way[k] -= parent[k];
          own = TurnBack(way, turned);
        } else {
          place = Turn(own, turned);
          for (size_t k = 0; k < 3; ++k) place[k] += parent[k];
        }
      }
      old_local.push_back(bone.local);
      local.push_back(own);
      joint.push_back(place);
      fixed.push_back(of_body && (name.ends_with("_Latch1") || name.ends_with("_Latch3")));
    }
    for (size_t i = 0; i < boss.bones.size(); ++i) {
      // Bones that the suit lacks, such as those of pistons, go with their parent.
      size_t known = i;
      while (!suit.index.contains(boss.bones[known].name)) {
        if (boss.bones[known].parent < 0) Bad("a skeleton has an unknown shape");
        known = size_t(boss.bones[known].parent);
      }
      suit_bones.push_back(uint8_t(suit.index.find(boss.bones[known].name)->second));
    }
  }

  Vector Move(const Vector& place) const {
    Vector out;
    for (size_t k = 0; k < 3; ++k) out[k] = hip_to[k] + (place[k] - hip_from[k]) * size;
    return out;
  }
};

// The body of Iron Monger is one piece that goes with its lowest spine bone. Six pistons
// lead from it to the shoulders. They hang on a higher bone, and each of their halves has
// one of its own that points it at the other half. The suits lack these and bend their
// spine more, which took the pistons off the back. So one end goes with the body here and
// the other with the shoulder, and what is between them stretches.
// Its head has no neck and sits in a hole of the body. A suit bends its neck far back to
// fly, which took the head through the body, so the head goes with the body too.
void AttachToBody(std::vector<Vertex>& vertices, const Skeleton& boss, const Shape& shape) {
  const auto find = [&](const std::string& name) {
    const auto found = boss.index.find("GAME_" + name);
    if (found == boss.index.end()) Bad("a skeleton has no bone " + name);
    return found->second;
  };
  const size_t body = find("C1_Spine1"), upper = find("C1_Spine4");
  // The bones of the suit that parts of the upper spine bone go with too.
  std::vector<uint8_t> suit_bones = shape.suit_bones;
  for (size_t i = 0; i < suit_bones.size(); ++i)
    if (i == upper || (boss.bones[i].name.find("Hydraulic") != std::string::npos &&
                       suit_bones[i] == shape.suit_bones[upper]))
      suit_bones[i] = shape.suit_bones[body];
  for (const std::string name : {"C1_Neck1", "C1_Neck2", "C1_Head1"})
    suit_bones[find(name)] = shape.suit_bones[body];
  struct Piston {
    size_t from, to;
  };
  std::map<size_t, Piston> pistons;
  for (const std::string side : {"L1", "R1"})
    for (const std::string kind : {"_Shoulder", "_Back", "_Chest"}) {
      const Piston piston{find(side + kind + "HydraulicA1"), find(side + kind + "HydraulicB1")};
      pistons[piston.from] = pistons[piston.to] = piston;
    }
  for (Vertex& vertex : vertices) {
    std::map<uint8_t, int> weights;
    for (size_t k = 0; k < 4; ++k) {
      const int weight = vertex.weights[k];
      if (!weight) continue;
      const size_t bone = vertex.bones[k];
      if (bone >= suit_bones.size()) Bad("the model has an unknown layout");
      const auto piston = pistons.find(bone);
      if (piston == pistons.end()) {
        weights[suit_bones[bone]] += weight;
        continue;
      }
      const auto [from, to] = piston->second;
      double along = 0, length = 0;
      for (size_t c = 0; c < 3; ++c) {
        const double way = boss.bones[to].joint[c] - boss.bones[from].joint[c];
        along += (vertex.position[c] - boss.bones[from].joint[c]) * way;
        length += way * way;
      }
      if (!(length > 0)) Bad("a skeleton has an unknown shape");
      // The joints at both ends keep their shape.
      const double part = std::clamp((along / length - 0.1) / 0.8, 0.0, 1.0);
      const int moved = int(std::lround(weight * part));
      weights[suit_bones[from]] += weight - moved;
      weights[suit_bones[to]] += moved;
    }
    std::vector<std::pair<int, uint8_t>> most;
    for (const auto& [bone, weight] : weights)
      if (weight) most.emplace_back(weight, bone);
    std::sort(most.rbegin(), most.rend());
    while (most.size() > 4) {
      most[0].first += most.back().first;
      most.pop_back();
    }
    vertex.weights = {};
    vertex.bones = {};
    for (size_t k = 0; k < most.size(); ++k) {
      vertex.weights[k] = uint8_t(most[k].first);
      vertex.bones[k] = most[k].second;
    }
  }
}

// Puts the new joints into every skeleton of the suit in a Havok file.
void Reshape(Bytes& data, const Shape& shape) {
  for (const size_t start : Havok::Starts(data)) {
    const Havok file(data, start);
    for (const auto& [object, name] : file.objects) {
      if (name != "hkaSkeleton") continue;
      const Skeleton skeleton(data, file, object);
      if (skeleton.bones.size() != shape.local.size()) continue;
      for (size_t i = 0; i < skeleton.bones.size(); ++i)
        for (size_t k = 0; k < 3; ++k) SetFloat(data, skeleton.bones[i].at + 4 * k, shape.local[i][k]);
    }
  }
}

// The matrices of the model take a place in it to a bone.
void ReshapeModel(Bytes& data, const Skeleton& suit, const Shape& shape) {
  if (U32(data, 12) != shape.joint.size()) Bad("a skeleton has an unknown layout");
  for (size_t i = 0; i < shape.joint.size(); ++i) {
    const size_t at = 16 + 76 * i + 12;
    const auto place = [&](const Vector& joint, size_t k) {
      double out = 0;
      for (size_t c = 0; c < 3; ++c) out -= joint[c] * F32(data, at + 16 * c + 4 * k);
      return out;
    };
    // Bones that hold no part of the model have a matrix of no use.
    bool used = true;
    for (size_t k = 0; k < 3; ++k)
      used &= std::abs(place(suit.bones[i].joint, k) - F32(data, at + 48 + 4 * k)) < 0.01;
    if (!used) continue;
    for (size_t k = 0; k < 3; ++k) SetFloat(data, at + 48 + 4 * k, place(shape.joint[i], k));
  }
}

// Changes where each bone is from its parent, all through an animation. One that
// is added to others only has differences, which stay.
void Retarget(Bytes& data, const Shape& shape) {
  const Havok file(data, 0);
  size_t animation = 0, binding = 0;
  bool plain = false;
  for (const auto& [object, name] : file.objects) {
    if (name == "hkaAnimationBinding") binding = object;
    if (name == "hkaDeltaCompressedSkeletalAnimation") animation = object;
    if (name == "hkaInterleavedSkeletalAnimation") animation = object, plain = true;
  }
  if (!animation || !binding) Bad("an animation has an unknown layout");
  const uint32_t tracks = U32(data, animation + 16);
  const size_t numbers = file.Follow(binding + 4);
  const auto bone_of = [&](size_t track) {
    const size_t bone = U16(data, numbers + 2 * track);
    if (bone >= shape.local.size()) Bad("an animation has an unknown layout");
    return bone;
  };
  // A thigh is far from its shin in a whole pose, and not in a difference.
  const auto whole = [&](const std::vector<std::pair<size_t, Vector>>& pose) {
    double sum = 0, rest = 0;
    for (const auto& [bone, place] : pose) {
      sum += Length(place);
      rest += Length(shape.old_local[bone]);
    }
    return sum > rest / 2;
  };
  const auto changed = [&](size_t bone, size_t k, double value) {
    return value + shape.local[bone][k] - shape.old_local[bone][k];
  };

  if (plain) {
    const size_t transforms = file.Follow(animation + 32);
    const uint32_t count = U32(data, animation + 36);
    if (!tracks || count % tracks) Bad("an animation has an unknown layout");
    std::vector<std::pair<size_t, Vector>> pose;
    const auto place = [&](size_t i) {
      return Vector{F32(data, transforms + 48 * i), F32(data, transforms + 48 * i + 4),
                    F32(data, transforms + 48 * i + 8)};
    };
    for (size_t track = 0; track < tracks; ++track)
      if (bone_of(track) > 8) pose.emplace_back(bone_of(track), place(track));
    if (!whole(pose)) return;
    for (size_t i = 0; i < count; ++i) {
      const size_t bone = bone_of(i % tracks);
      for (size_t k = 0; k < 3; ++k)
        SetFloat(data, transforms + 48 * i + 4 * k,
                 shape.fixed[bone] ? shape.local[bone][k] : changed(bone, k, place(i)[k]));
    }
    return;
  }

  // Each of the ten numbers of a track, three of them its place, is either the
  // same all through, or has its value at the start of each block of poses and
  // the steps from one pose to the next.
  const auto word = [&](size_t index) { return U32(data, animation + 4 * index); };
  const size_t buffer = file.Follow(animation + 0x5c);
  const uint32_t poses = word(8), block_poses = word(9), moving = word(11), widths = word(14),
                 blocks_at = word(15), masks = word(17), block_size = word(21);
  if (!poses || !block_poses || block_poses > 256) Bad("an animation has an unknown layout");
  size_t still = word(19), mover = 0;
  struct Number {
    size_t bone, axis, at;
    bool moves;
  };
  std::vector<Number> places;
  std::vector<std::pair<size_t, Vector>> pose;
  for (size_t track = 0; track < tracks; ++track) {
    const View bits = Part(data, buffer + masks + 2 * track, 2);
    const uint32_t mask = bits[0] | uint32_t(bits[1]) << 8;
    const auto numbers_of = [&](uint32_t kind, uint32_t first_bit, size_t count, auto&& each) {
      for (size_t k = 0; k < count; ++k) {
        if (kind == 2) continue;  // It is that of no change.
        const bool moves = kind == 0 && (mask >> (first_bit - k) & 1);
        each(k, moves ? mover : still, moves);
        if (moves) ++mover;
        else still += 4;
      }
    };
    const auto skip = [](size_t, size_t, bool) {};
    const size_t bone = bone_of(track);
    numbers_of(mask & 3, 8, 3,
               [&](size_t k, size_t at, bool moves) { places.push_back({bone, k, at, moves}); });
    numbers_of(mask >> 2 & 3, 12, 4, skip);
    numbers_of(mask >> 4 & 3, 15, 3, skip);
    pose.emplace_back(bone, Vector{});
  }
  if (still != word(12) || mover != moving) Bad("an animation has an unknown layout");
  const size_t blocks = (poses + block_poses - 1) / block_poses;
  std::vector<std::vector<size_t>> starts(blocks);
  if (moving)
    for (size_t block = 0; block < blocks; ++block) {
      const size_t steps = std::min<size_t>(block_poses, poses - block * block_poses) - 1;
      size_t at = buffer + blocks_at + block * block_size;
      for (size_t i = 0; i < moving; ++i) {
        starts[block].push_back(at);
        at += 4 + (steps * Part(data, buffer + widths + i, 1)[0] + 7) / 8;
      }
      if (at != buffer + blocks_at + (block + 1 < blocks ? (block + 1) * block_size : word(16)))
        Bad("an animation has an unknown layout");
    }
  std::map<size_t, size_t> track_of;
  for (size_t i = 0; i < pose.size(); ++i) track_of[pose[i].first] = i;
  for (const Number& number : places)
    pose[track_of[number.bone]].second[number.axis] =
        LittleFloat(data, number.moves ? starts[0][number.at] : buffer + number.at);
  std::erase_if(pose, [](const auto& entry) { return entry.first <= 8; });  // Not of the body.
  if (!whole(pose)) return;
  for (const Number& number : places) {
    const auto set = [&](size_t at) {
      SetLittleFloat(data, at, changed(number.bone, number.axis, LittleFloat(data, at)));
    };
    if (number.moves) {
      for (const auto& block : starts) set(block[number.at]);
    } else if (shape.fixed[number.bone]) {
      SetLittleFloat(data, buffer + number.at, shape.local[number.bone][number.axis]);
    } else {
      set(buffer + number.at);
    }
  }
}

// A mesh of an Xbox 360 model, added to `vertices` and `triangles`.
void ReadMesh(const Source& from, const std::string& name, size_t material,
              std::vector<Vertex>& vertices, std::vector<Triangle>& triangles,
              std::vector<size_t>& materials) {
  const View header = from.Get(name + "_vb"), data = from.Get(name + "_vb_gpudata"),
             indices = from.Get(name + "_ib_gpudata"), mesh = from.Get(name + "_mesh");
  const uint32_t count = U32(header, 12), stride = U32(header, 44), second = U32(header, 48);
  if (!count || count >= kRestart || U32(header, 28) != 20 || stride < 12 || stride > 64)
    Bad("the model has an unknown layout");
  const uint32_t first = uint32_t(vertices.size()), bone_count = (U32(mesh, 8) - 0x28) / 4;
  for (uint32_t i = 0; i < count; ++i) {
    const View a = Part(data, 20 * size_t(i), 20), b = Part(data, second + stride * size_t(i), 12);
    Vertex vertex;
    for (size_t k = 0; k < 3; ++k) {
      vertex.position[k] = F32(a, 4 * k);
      vertex.normal[k] = int8_t(b[3 - k]);
    }
    for (size_t k = 0; k < 4; ++k) {
      vertex.weights[k] = a[15 - k];
      vertex.tangent[k] = int8_t(b[11 - k]);
      if (!vertex.weights[k]) continue;
      if (a[19 - k] >= bone_count) Bad("the model has an unknown layout");
      const uint32_t bone = U32(mesh, 0x38 + 4 * size_t(a[19 - k]));
      if (bone > 255) Bad("the model has an unknown layout");
      vertex.bones[k] = uint8_t(bone);
    }
    for (size_t k = 0; k < 2; ++k) {
      const uint16_t half = U16(b, 4 + 2 * k);
      const int exponent = half >> 10 & 31;
      const double value = exponent ? std::ldexp(double(1024 + (half & 1023)), exponent - 25)
                                    : std::ldexp(double(half & 1023), -24);
      vertex.uv[k] = float(half & 0x8000 ? -value : value);
    }
    vertices.push_back(vertex);
    materials.push_back(material);
  }
  // Strips. Every second triangle of one is turned.
  std::vector<uint32_t> run;
  for (size_t i = 0; i <= indices.size() / 2; ++i) {
    const uint32_t v = i < indices.size() / 2 ? U16(indices, 2 * i) : kRestart;
    if (v == kRestart) {
      run.clear();
      continue;
    }
    if (v >= count) Bad("the model has an unknown layout");
    run.push_back(first + v);
    const size_t n = run.size();
    if (n < 3) continue;
    const uint32_t x = run[n - 3], y = run[n - 2], z = run[n - 1];
    if (x == y || y == z || x == z) continue;
    triangles.push_back(n % 2 ? Triangle{x, y, z} : Triangle{y, x, z});
  }
}

// Brings every triangle into the picture, not one of its repeats. With two
// materials, their pictures stand side by side in one twice as large.
void PlaceTexture(std::vector<Vertex>& vertices, std::vector<Triangle>& triangles,
                  const std::vector<size_t>& materials, bool two) {
  std::map<std::array<uint32_t, 3>, uint32_t> placed;
  std::vector<Vertex> out;
  for (Triangle& triangle : triangles) {
    std::array<double, 2> shift;
    for (size_t k = 0; k < 2; ++k) {
      shift[k] = INFINITY;
      for (const uint32_t v : triangle) shift[k] = std::min(shift[k], double(vertices[v].uv[k]));
      shift[k] = std::floor(shift[k] + 1e-4);
      if (std::abs(shift[k]) > 100) Bad("the model has an unknown layout");
    }
    for (uint32_t& v : triangle) {
      const std::array<uint32_t, 3> key{v, uint32_t(int(shift[0])), uint32_t(int(shift[1]))};
      const auto [entry, added] = placed.try_emplace(key, uint32_t(out.size()));
      if (added) {
        Vertex vertex = vertices[v];
        for (size_t k = 0; k < 2; ++k) vertex.uv[k] -= float(shift[k]);
        if (two) {
          vertex.uv[0] = vertex.uv[0] / 2 + (materials[v] ? 0.5f : 0.0f);
          vertex.uv[1] /= 2;
        }
        out.push_back(vertex);
      }
      v = entry->second;
    }
  }
  vertices = std::move(out);
}

Bytes Decompress(View in, size_t size) {
  Bytes out;
  out.reserve(size);
  for (size_t i = 0; i < in.size();) {
    const uint8_t code = in[i++];
    if (code < 32) {
      Append(out, Part(in, i, size_t(code) + 1));
      i += size_t(code) + 1;
      continue;
    }
    size_t length = code >> 5;
    if (length == 7) length += Part(in, i++, 1)[0];
    const size_t distance = (size_t(code & 31) << 8) + Part(in, i++, 1)[0] + 1;
    if (distance > out.size()) Bad("a texture is damaged");
    for (size_t k = 0; k < length + 2; ++k) out.push_back(out[out.size() - distance]);
  }
  if (out.size() != size) Bad("a texture is damaged");
  return out;
}

// The blocks of each level of a texture, in rows.
struct Blocks {
  uint32_t width = 0, bytes = 0;
  std::vector<Bytes> levels;
};

Blocks ReadTexture(const Source& from, const std::string& name) {
  const View header = from.Get(name), data = from.Get(name + "_StreamingSurfaces0");
  const uint32_t format = U32(header, 8), width = U32(header, 12);
  if (width < 64 || width > 2048 || !std::has_single_bit(width) || U32(header, 16) != width ||
      (format != 0 && format != 3 && format != 6))
    Bad("a texture has an unknown layout");
  Blocks out{width, format ? 16u : 8u, {}};
  size_t total = 0;
  const auto levels = Levels(width, out.bytes, total);
  const Bytes tiled = Decompress(data, total);
  for (const Level& level : levels) {
    Bytes blocks(size_t(level.blocks) * level.blocks * out.bytes);
    for (uint32_t y = 0; y < level.blocks; ++y)
      for (uint32_t x = 0; x < level.blocks; ++x) {
        const size_t at = level.at + TiledOffset(x + level.x, y + level.y, level.pitch, format ? 4 : 3);
        const View block = Part(tiled, at, out.bytes);
        for (size_t k = 0; k < out.bytes; ++k)
          blocks[(size_t(y) * level.blocks + x) * out.bytes + (k ^ 1)] = block[k];
      }
    out.levels.push_back(std::move(blocks));
  }
  return out;
}

Bytes WriteTexture(const Blocks& from) {
  size_t total = 0;
  const auto levels = Levels(from.width, from.bytes, total);
  Bytes out(total);
  for (size_t i = 0; i < levels.size(); ++i)
    for (uint32_t y = 0; y < levels[i].blocks; ++y)
      for (uint32_t x = 0; x < levels[i].blocks; ++x) {
        const Level& level = levels[i];
        const size_t to = level.at + TiledOffset(x + level.x, y + level.y, level.pitch,
                                                 from.bytes == 16 ? 4 : 3);
        for (size_t k = 0; k < from.bytes; ++k)
          out[to + k] = from.levels[i][(size_t(y) * level.blocks + x) * from.bytes + (k ^ 1)];
      }
  return out;
}

// Two textures side by side, and once more below. The smallest levels are those
// of the first.
Blocks SideBySide(const Blocks& a, const Blocks& b) {
  if (a.width != b.width || a.bytes != b.bytes) Bad("the textures of the model do not match");
  Blocks out{a.width * 2, a.bytes, {}};
  for (uint32_t width = out.width, i = 0; width; width /= 2, ++i) {
    if (width < 8) {
      out.levels.push_back(a.levels[i - 1]);
      continue;
    }
    const uint32_t blocks = width / 4, half = blocks / 2;
    Bytes level(size_t(blocks) * blocks * a.bytes);
    for (uint32_t y = 0; y < blocks; ++y)
      for (uint32_t x = 0; x < blocks; ++x) {
        const Bytes& from = (x < half ? a : b).levels[i];
        std::copy_n(from.begin() + ptrdiff_t((size_t(y % half) * half + x % half) * a.bytes), a.bytes,
                    level.begin() + ptrdiff_t((size_t(y) * blocks + x) * a.bytes));
      }
    out.levels.push_back(std::move(level));
  }
  return out;
}

// Gives the lights of a boss one strong color. A suit only shines in the color
// of its picture, and the lights of the bosses are nearly white in theirs.
void ColorLights(Blocks& picture, const Blocks& mask, const std::array<double, 3>& color) {
  if (picture.bytes != 16 || mask.bytes != 8) Bad("a texture has an unknown layout");
  for (size_t i = 0; i < picture.levels.size(); ++i) {
    const uint32_t blocks = std::max(1u, (picture.width >> i) / 4);
    // The mask is smaller, so look for the level of it with half the size.
    size_t j = 0;
    while (j + 1 < mask.levels.size() && (mask.width >> j) > (picture.width >> i) / 2) ++j;
    const uint32_t mask_blocks = std::max(1u, (mask.width >> j) / 4);
    for (uint32_t y = 0; y < blocks; ++y)
      for (uint32_t x = 0; x < blocks; ++x) {
        // The quarter of the block of the mask that covers this block.
        const uint32_t mx = std::min(x / 2, mask_blocks - 1), my = std::min(y / 2, mask_blocks - 1);
        const uint8_t* bits = mask.levels[j].data() + (size_t(my) * mask_blocks + mx) * 8 + 4;
        size_t lit = 0;
        for (size_t k = 0; k < 4; ++k) {
          const size_t row = (y & 1) * 2 + k / 2, column = (x & 1) * 2 + k % 2;
          const uint32_t step = bits[row] >> (2 * column) & 3;  // 0 and 2 are the brighter two.
          lit += step == 0 || step == 2;
        }
        if (lit < 2) continue;
        uint8_t* block = picture.levels[i].data() + (size_t(y) * blocks + x) * 16 + 8;
        for (size_t end = 0; end < 2; ++end) {
          const uint32_t old = block[2 * end] | uint32_t(block[2 * end + 1]) << 8;
          const double bright = std::max({double(old >> 11) / 31, double(old >> 5 & 63) / 63,
                                          double(old & 31) / 31});
          const uint32_t red = uint32_t(std::lround(color[0] * bright * 31)),
                         green = uint32_t(std::lround(color[1] * bright * 63)),
                         blue = uint32_t(std::lround(color[2] * bright * 31));
          const uint32_t next = red << 11 | green << 5 | blue;
          block[2 * end] = uint8_t(next);
          block[2 * end + 1] = uint8_t(next >> 8);
        }
      }
  }
}

// A boss's mask is white where the model glows. A suit's has the glow in red,
// a middle green, and the kind of metal in blue.
Blocks SuitMask(Blocks mask) {
  if (mask.bytes != 8) Bad("a texture has an unknown layout");
  for (Bytes& level : mask.levels)
    for (size_t at = 0; at < level.size(); at += 8) {
      uint8_t* block = level.data() + at;
      const uint32_t c0 = block[0] | uint32_t(block[1]) << 8, c1 = block[2] | uint32_t(block[3]) << 8;
      const double r0 = double(c0 >> 11) / 31, r1 = double(c1 >> 11) / 31;
      const std::array<double, 4> red{r0, r1, c0 > c1 ? (2 * r0 + r1) / 3 : (r0 + r1) / 2,
                                      c0 > c1 ? (r0 + 2 * r1) / 3 : 0};
      uint32_t bits = 0, old = 0;
      for (size_t k = 0; k < 4; ++k) old |= uint32_t(block[4 + k]) << (8 * k);
      for (size_t i = 0; i < 16; ++i) {
        // One mask is a little grey where nothing glows.
        const double glow = std::max(0.0, (red[old >> (2 * i) & 3] - 0.12) / 0.88);
        constexpr std::array<uint32_t, 4> kSteps{1, 3, 2, 0};
        bits |= kSteps[size_t(std::lround(std::min(glow, 1.0) * 3))] << (2 * i);
      }
      constexpr uint32_t kGlow = 31u << 11 | 30u << 5, kPlain = 30u << 5;
      block[0] = uint8_t(kGlow & 255);
      block[1] = uint8_t(kGlow >> 8);
      block[2] = uint8_t(kPlain & 255);
      block[3] = uint8_t(kPlain >> 8);
      for (size_t k = 0; k < 4; ++k) block[4 + k] = uint8_t(bits >> (8 * k));
    }
  return mask;
}

}  // namespace

Bytes ConvertBoss(View level, Boss boss, View model_suit, std::string_view model_name) {
  const Fit& fit = kFits[boss == Boss::kTitaniumMan];
  const Package from(level), layout(model_suit);
  const std::string prefix = "IronMan_" + std::string(model_name),
                    model = std::string(fit.model) + "Model";
  Source source, suit;
  for (const Entry& entry : from.entries)
    if (entry.name.starts_with(fit.model)) source.parts[entry.name] = &entry;
  for (const Entry& entry : layout.entries)
    if (!entry.name.empty()) suit.parts[Replace(entry.name, prefix, "@")] = &entry;
  if (!source.parts.contains(model)) Bad("the level has no " + model);

  std::vector<Vertex> vertices;
  std::vector<Triangle> triangles;
  std::vector<size_t> materials;
  const bool two = !fit.textures[1].empty();
  // Of the three meshes of Titanium Man, the last two are of the first material.
  const uint32_t mesh_count = U32(source.Get(model), 48);
  for (uint32_t i = 0; i < mesh_count && i < 8; ++i)
    ReadMesh(source, model + std::to_string(i), two && i == 0 ? 1 : 0, vertices, triangles, materials);
  const Skeleton boss_skeleton =
      ReadSkeleton(source.Get(std::string(fit.model) + "Characters_Havok_skel"));
  const Skeleton suit_skeleton = ReadSkeleton(suit.Get("@Characters_Havok_skel"));
  double floor = INFINITY;
  for (const Vertex& vertex : vertices) floor = std::min(floor, double(vertex.position[1]));
  const Shape shape(boss_skeleton, suit_skeleton, floor);
  if (fit.one_body) AttachToBody(vertices, boss_skeleton, shape);
  for (Vertex& vertex : vertices) {
    const Vector place = shape.Move({vertex.position[0], vertex.position[1], vertex.position[2]});
    for (size_t k = 0; k < 3; ++k) vertex.position[k] = float(place[k]);
    for (size_t k = 0; k < 4; ++k) {
      if (fit.one_body || !vertex.weights[k]) continue;  // Those have their bones already.
      if (vertex.bones[k] >= shape.suit_bones.size()) Bad("the model has an unknown layout");
      vertex.bones[k] = shape.suit_bones[vertex.bones[k]];
    }
  }
  PlaceTexture(vertices, triangles, materials, two);
  const auto split = Split(triangles, vertices);
  const std::array<MeshParts, 2> meshes{MakeMesh(vertices, split[0]), MakeMesh(vertices, split[1])};
  Bytes bounds;
  std::array<double, 3> low, high;
  low.fill(INFINITY);
  high.fill(-INFINITY);
  for (const Vertex& vertex : vertices)
    for (size_t k = 0; k < 3; ++k) {
      low[k] = std::min(low[k], double(vertex.position[k]));
      high[k] = std::max(high[k], double(vertex.position[k]));
    }
  double length = 0;
  for (size_t k = 0; k < 3; ++k) {
    PutFloat(bounds, (low[k] + high[k]) / 2);
    length += (high[k] - low[k]) * (high[k] - low[k]);
  }
  PutFloat(bounds, std::sqrt(length) / 2);
  for (const double value : low) PutFloat(bounds, value);
  for (const double value : high) PutFloat(bounds, value);

  std::map<std::string, Blocks, std::less<>> textures;
  for (const std::string kind : {"diffuse", "normal", "mask"}) {
    const auto read = [&](std::string_view material) {
      Blocks blocks = ReadTexture(source, std::string(material) + "_" + kind);
      if (kind == "mask") return SuitMask(std::move(blocks));
      if (kind == "diffuse" && fit.glow[1] > 0)
        ColorLights(blocks, SuitMask(ReadTexture(source, std::string(material) + "_mask")), fit.glow);
      return blocks;
    };
    Blocks first = read(fit.textures[0]);
    textures["@_SHD_" + kind] = two ? SideBySide(first, read(fit.textures[1])) : std::move(first);
  }

  std::vector<NewPart> parts;
  for (size_t k = 0; k < layout.entries.size(); ++k) {
    const Entry& entry = layout.entries[k];
    const std::string key = Replace(entry.name, prefix, "@");
    constexpr std::string_view kSurfaces = "_StreamingSurfaces0";
    NewPart part;
    part.type = entry.type;
    part.data = Copy(entry.data);
    // Its size when it is not compressed.
    part.full_size = U32(model_suit, TableEntry(layout, k) + 12);
    if (key.starts_with("@Model0_") || key.starts_with("@Model1_")) {
      const Bytes* data = PartOf(meshes[key[6] == '1'], std::string_view(key).substr(7));
      if (!data) Bad("the Xbox 360 suit has an unknown part " + entry.name);
      part.data = *data;
      part.full_size = part.data.size();
    } else if (entry.name.starts_with("HavokAnim_")) {
      Retarget(part.data, shape);
    } else if (key == "@Characters_Havok_skel" || key == "@Ragdoll") {
      Reshape(part.data, shape);
    } else if (key == "@Model_skeleton") {
      ReshapeModel(part.data, suit_skeleton, shape);
    } else if (key == "@Model") {
      if (part.data.size() < 48) Bad("the Xbox 360 suit has an unknown layout");
      std::copy(bounds.begin(), bounds.end(), part.data.begin() + 8);
    } else if (EndsWith(key, kSurfaces)) {
      const auto texture = textures.find(key.substr(0, key.size() - kSurfaces.size()));
      if (texture != textures.end()) {
        const Bytes full = WriteTexture(texture->second);
        part.full_size = full.size();
        part.data = Compress(full);
      }
    } else if (const auto texture = textures.find(key); texture != textures.end()) {
      // 0, 16, format, width, height, levels, 1.
      if (part.data.size() != 28) Bad("the Xbox 360 suit has an unknown layout");
      Bytes size;
      Put32(size, {texture->second.width, texture->second.width,
                   uint32_t(texture->second.levels.size())});
      std::copy(size.begin(), size.end(), part.data.begin() + 12);
    }
    part.links = Links(layout, k);
    parts.push_back(std::move(part));
  }
  return Assemble(layout, parts, prefix, prefix);
}

}  // namespace ironman
