// Copyright (c) Choreo contributors

#include "common.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace choreo::document::codegen::detail {

std::string Number(double value) {
  if (!std::isfinite(value)) {
    throw std::invalid_argument("Code generation values must be finite");
  }
  char buffer[128];
  const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer),
                                          value, std::chars_format::general);
  if (error != std::errc{}) {
    throw std::runtime_error("Cannot format code generation number");
  }
  std::string result{buffer, end};
  if (result.find_first_of(".eE") == std::string::npos) {
    result += ".0";
  }
  return result;
}

bool ValidIdentifier(std::string_view value) {
  static const std::set<std::string_view> keywords{"abstract",
                                                   "alignas",
                                                   "alignof",
                                                   "and",
                                                   "and_eq",
                                                   "as",
                                                   "assert",
                                                   "async",
                                                   "await",
                                                   "bool",
                                                   "boolean",
                                                   "break",
                                                   "byte",
                                                   "case",
                                                   "catch",
                                                   "char",
                                                   "char16_t",
                                                   "char32_t",
                                                   "char8_t",
                                                   "class",
                                                   "compl",
                                                   "concept",
                                                   "const",
                                                   "const_cast",
                                                   "consteval",
                                                   "constexpr",
                                                   "constinit",
                                                   "continue",
                                                   "co_await",
                                                   "co_return",
                                                   "co_yield",
                                                   "def",
                                                   "default",
                                                   "del",
                                                   "do",
                                                   "double",
                                                   "elif",
                                                   "else",
                                                   "enum",
                                                   "except",
                                                   "explicit",
                                                   "export",
                                                   "extends",
                                                   "extern",
                                                   "false",
                                                   "False",
                                                   "final",
                                                   "finally",
                                                   "float",
                                                   "for",
                                                   "friend",
                                                   "from",
                                                   "global",
                                                   "goto",
                                                   "if",
                                                   "implements",
                                                   "import",
                                                   "in",
                                                   "inline",
                                                   "instanceof",
                                                   "int",
                                                   "interface",
                                                   "is",
                                                   "lambda",
                                                   "long",
                                                   "mutable",
                                                   "namespace",
                                                   "native",
                                                   "new",
                                                   "nonlocal",
                                                   "not",
                                                   "not_eq",
                                                   "None",
                                                   "null",
                                                   "nullptr",
                                                   "operator",
                                                   "or",
                                                   "or_eq",
                                                   "package",
                                                   "pass",
                                                   "permits",
                                                   "private",
                                                   "protected",
                                                   "public",
                                                   "raise",
                                                   "record",
                                                   "reflexpr",
                                                   "register",
                                                   "reinterpret_cast",
                                                   "return",
                                                   "sealed",
                                                   "short",
                                                   "signed",
                                                   "sizeof",
                                                   "static",
                                                   "static_assert",
                                                   "static_cast",
                                                   "strictfp",
                                                   "struct",
                                                   "super",
                                                   "switch",
                                                   "synchronized",
                                                   "template",
                                                   "this",
                                                   "thread_local",
                                                   "throw",
                                                   "throws",
                                                   "transient",
                                                   "True",
                                                   "try",
                                                   "typedef",
                                                   "typeid",
                                                   "typename",
                                                   "union",
                                                   "unsigned",
                                                   "using",
                                                   "var",
                                                   "virtual",
                                                   "void",
                                                   "volatile",
                                                   "wchar_t",
                                                   "while",
                                                   "with",
                                                   "xor",
                                                   "xor_eq",
                                                   "yield"};
  const auto letter = [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
  };
  if (value.empty() || !letter(value.front()) || keywords.contains(value)) {
    return false;
  }
  return std::all_of(value.begin() + 1, value.end(), [&](char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '_';
  });
}

void RequireIdentifier(std::string_view value) {
  if (!ValidIdentifier(value)) {
    throw std::invalid_argument("Not a valid code generation identifier: " +
                                std::string{value});
  }
}

NamespaceNode GetVariableNamespaces(const Json& project) {
  NamespaceNode root;
  for (const auto& [id, variable] :
       project.at("variables").at("variables").get_object()) {
    const auto name = variable.at("name").get_string();
    RequireIdentifier(name);
    auto* scope = &root;
    const auto path = variable.at("namespacePath").get_string();
    for (std::size_t start = 0; start < path.size();) {
      const auto end = path.find('.', start);
      const auto part = path.substr(start, end - start);
      RequireIdentifier(part);
      scope = &scope->children[part];
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
      if (start == path.size()) {
        throw std::invalid_argument("Empty namespace component");
      }
    }
    if (!scope->definitions.emplace(name, variable).second) {
      throw std::invalid_argument("Duplicate variable: " + name);
    }
  }
  return root;
}

std::vector<TrajectoryMetadata> GetTrajectoryMetadata(
    const Json& trajectories) {
  std::vector<TrajectoryMetadata> entries;
  std::set<std::string> names;
  for (const auto& trajectory : trajectories.get_array()) {
    const auto& output = trajectory.at("output");
    if (output.is_null() || output.at("trajectory").is_null()) {
      continue;
    }
    const auto& samples = output.at("trajectory").at("samples").get_array();
    if (samples.empty()) {
      continue;
    }
    const auto name = trajectory.at("name").get_string();
    RequireIdentifier(name);
    if (!names.insert(name).second) {
      throw std::invalid_argument("Duplicate trajectory name: " + name);
    }
    const auto& splits = output.at("splits").get_array();
    std::vector<std::size_t> indices;
    for (const auto& split : splits) {
      if ((!split.is_int() && !split.is_uint()) ||
          (split.is_int() && split.get_int() < 0)) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      const auto raw = split.is_uint()
                           ? split.get_uint()
                           : static_cast<std::uint64_t>(split.get_int());
      if (raw >= samples.size()) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      const auto index = static_cast<std::size_t>(raw);
      if (!indices.empty() && index <= indices.back()) {
        throw std::invalid_argument("Invalid trajectory split indices: " +
                                    name);
      }
      indices.push_back(index);
    }
    if (indices.empty() || indices.front() != 0) {
      throw std::invalid_argument("Invalid trajectory split indices: " + name);
    }
    entries.push_back({name, std::nullopt,
                       samples.back().at("time").get_number(),
                       samples.front().at("pose"), samples.back().at("pose")});
    if (indices.size() > 1) {
      indices.push_back(samples.size() - 1);
      for (std::size_t index = 0; index + 1 < indices.size(); ++index) {
        const auto& first = samples[indices[index]];
        const auto& last = samples[indices[index + 1]];
        entries.push_back(
            {name, index,
             last.at("time").get_number() - first.at("time").get_number(),
             first.at("pose"), last.at("pose")});
      }
    }
  }
  return entries;
}

}  // namespace choreo::document::codegen::detail
