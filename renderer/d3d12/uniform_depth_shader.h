#pragma once

#include <array>
#include <string_view>

namespace ironman::edram {
// A deliberately small, fail-closed recognizer on the pinned SDK's analyzed
// instruction stream. This permits the observed float XYZ fetch with W=1,
// an unrelated interpolator export, and a direct position export. It doesn't
// assume that an arbitrary depth-only shader writes the input rectangle.
inline bool IsPositionPassthrough(std::string_view program) {
  constexpr std::array<std::string_view, 10> ops{
      "exec", "", "vfetch_mini r0, Offset=3, DataFormat=FMT_32_32_32_32_FLOAT, Signed=true, NumFormat=integer",
      "alloc interpolators", "exec", "max o0, r0, r0", "alloc position",
      "exec", "max oPos, r1, r1", "exece"};
  size_t index = 0;
  while (!program.empty()) {
    const auto end = program.find('\n');
    auto line = program.substr(0, end);
    program.remove_prefix(end == program.npos ? program.size() : end + 1);
    if (line.starts_with("/*")) {
      const auto comment = line.find("*/");
      if (comment == line.npos) return false;
      line.remove_prefix(comment + 2);
    }
    const auto first = line.find_first_not_of(" \t\r");
    if (first == line.npos) continue;
    line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
    if (index == 1) {
      constexpr std::string_view prefix = "vfetch_full r1.xyz1, r0.x, vf";
      constexpr std::string_view suffix =
          ", DataFormat=FMT_32_32_32_FLOAT, Stride=7, Signed=true, NumFormat=integer, PrefetchCount=";
      if (!line.starts_with(prefix)) return false;
      line.remove_prefix(prefix.size());
      const auto digits = line.find_first_not_of("0123456789");
      if (!digits || digits == line.npos || !line.substr(digits).starts_with(suffix))
        return false;
      line.remove_prefix(digits + suffix.size());
      if (line.empty() || line.find_first_not_of("0123456789") != line.npos)
        return false;
    } else if (index == ops.size()) {
      if (line != "max r0._, c0, c0") return false;
    } else if (index > ops.size() || line != ops[index]) {
      return false;
    }
    ++index;
  }
  return index == ops.size() + 1;
}
}
