// Copyright (c) Choreo contributors

#include "format.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "utf.hpp"

namespace choreo::expression::completion::detail {
namespace {

std::string dimension_label(Dimension dimension) {
  normalize(dimension);
  std::string label;
  for (const auto& [name, exponent] : dimension) {
    if (!label.empty()) {
      label += " ";
    }
    label += name;
    if (exponent != 1) {
      label += "^" + std::to_string(exponent);
    }
  }
  return label.empty() ? "dimensionless" : label;
}

std::string signature_label(const Function& function, std::size_t offset) {
  std::string label = function.name + "(";
  for (std::size_t index = offset; index < function.parameter_types.size();
       ++index) {
    if (index != offset) {
      label += ", ";
    }
    if (has_parameter_names(function)) {
      label += function.parameter_names[index] + ": ";
    }
    label += function.parameter_types[index];
  }
  if (function.variadic) {
    label += function.parameter_types.size() > offset ? ", ..." : "...";
  }
  return label + ") -> " + function.return_type;
}

std::string default_argument(std::string_view name, std::string_view type) {
  if (name == "vertexCount") {
    return "6";
  }
  if (name == "cos") {
    return "1";
  }
  if (name == "sin") {
    return "0";
  }
  if (type == "Length") {
    if (name == "width" || name == "height" || name == "radius" ||
        name == "xSemiAxis" || name == "ySemiAxis") {
      return "1 m";
    }
    return "0 m";
  }
  if (type == "Angle") {
    return "0 rad";
  }
  if (type == "Rotation") {
    return "Rotation(0 rad)";
  }
  if (type == "Translation") {
    if (name == "maxCorner") {
      return "Translation(1 m, 1 m)";
    }
    return "Translation(0 m, 0 m)";
  }
  if (type == "Pose") {
    return "Pose()";
  }
  if (type == "Quantity") {
    return "0";
  }
  if (name == "radius") {
    return "1";
  }
  return "0";
}

std::string escape_snippet_text(std::string_view text) {
  std::string escaped;
  for (const char character : text) {
    if (character == '\\' || character == '$' || character == '}') {
      escaped.push_back('\\');
    }
    escaped.push_back(character);
  }
  return escaped;
}

struct ConstructorCompletion {
  std::string text;
  std::string snippet;
  std::size_t cursor;
  std::string label;
  std::string signature;
};

std::string constructor_option_label(const Function& function,
                                     bool include_types = false) {
  std::string label = function.name + "(";
  for (std::size_t index = 0; index < function.parameter_types.size();
       ++index) {
    if (index != 0) {
      label += ", ";
    }
    if (has_parameter_names(function)) {
      label += function.parameter_names[index];
      if (include_types) {
        label += ": " + function.parameter_types[index];
      }
    } else {
      label += function.parameter_types[index];
    }
  }
  return label + ")";
}

std::vector<ConstructorCompletion> make_constructor_completions(
    std::string_view name, const std::vector<const Function*>& overloads) {
  std::map<std::string, std::size_t> label_counts;
  for (const auto* function : overloads) {
    ++label_counts[constructor_option_label(*function)];
  }
  // Build both a plain-text insertion and an LSP snippet for each distinct
  // constructor signature. Parameter types disambiguate duplicate labels.
  std::vector<ConstructorCompletion> completions;
  for (const auto* function : overloads) {
    std::string arguments;
    std::string snippet_arguments;
    std::size_t cursor = utf16_length(name) + 2;
    for (std::size_t index = 0; index < function->parameter_types.size();
         ++index) {
      const auto parameter_name =
          has_parameter_names(*function)
              ? std::string_view(function->parameter_names[index])
              : std::string_view{};
      const auto value =
          default_argument(parameter_name, function->parameter_types[index]);
      if (index != 0) {
        arguments += ", ";
        snippet_arguments += ", ";
      } else {
        cursor = utf16_length(name) + 1 + utf16_length(value);
      }
      arguments += value;
      snippet_arguments += "${" + std::to_string(index + 1) + ":" +
                           escape_snippet_text(value) + "}";
    }
    const auto label = constructor_option_label(*function);
    completions.push_back(
        {std::string(name) + "(" + arguments + ")",
         std::string(name) + "(" + snippet_arguments + ")$0", cursor,
         constructor_option_label(*function, label_counts[label] > 1),
         signature_label(*function, 0)});
  }
  return completions;
}

}  // namespace

std::vector<Signature> format_signatures(
    const std::vector<const Function*>& functions, std::size_t offset) {
  std::vector<Signature> signatures;
  for (const auto* function : functions) {
    std::vector<std::string> parameter_names;
    if (has_parameter_names(*function)) {
      parameter_names.assign(function->parameter_names.begin() + offset,
                             function->parameter_names.end());
    }
    signatures.push_back({function->name,
                          function->return_type,
                          {function->parameter_types.begin() + offset,
                           function->parameter_types.end()},
                          function->variadic,
                          std::move(parameter_names)});
  }
  return signatures;
}

std::string format_argument_diagnostic(std::string_view name, std::size_t index,
                                       const std::set<std::string>& expected,
                                       const Type& actual) {
  std::string label;
  for (const auto& parameter : expected) {
    label += (label.empty() ? "" : " or ") + parameter;
  }
  return std::string{name} + " argument " + std::to_string(index + 1) +
         ": expected " + label + ", but this expression produces " +
         (actual.dimension ? dimension_label(*actual.dimension) : actual.name) +
         ".";
}

std::vector<Item> format_items(const std::vector<Candidate>& candidates,
                               std::string_view expression, std::size_t start,
                               std::size_t end) {
  std::vector<Item> items;
  const auto remaining = expression.find_first_not_of(" \t\r\n", end);
  const auto edit_start = utf16_length(expression.substr(0, start));
  const auto edit_end = utf16_length(expression.substr(0, end));
  for (const auto& candidate : candidates) {
    const auto& name = candidate.name;
    const bool callable = candidate.kind == CandidateKind::function ||
                          candidate.kind == CandidateKind::method;
    const bool member = candidate.kind == CandidateKind::method;
    Item item{name};
    if (candidate.kind == CandidateKind::variable) {
      const auto& type = *candidate.type;
      item.kind = "Variable";
      item.detail =
          type.name +
          (type.dimension ? ", " + dimension_label(*type.dimension) : "");
    } else if (candidate.kind == CandidateKind::unit) {
      const auto& type = *candidate.type;
      item.kind = "Unit";
      item.detail =
          type.dimension ? dimension_label(*type.dimension) : type.name;
    } else {
      item.kind = member ? "Method" : "Function";
      std::set<std::string> return_types;
      for (const auto* function : candidate.overloads) {
        return_types.insert(function->return_type);
        if (!member && function->return_type == name) {
          item.kind = "Constructor";
        }
      }
      for (const auto& return_type : return_types) {
        item.detail += (item.detail.empty() ? "" : " | ") + return_type;
      }
      for (const auto* function : candidate.display_overloads) {
        item.signatures.push_back(signature_label(*function, member ? 1 : 0));
      }
    }
    const bool insert_call = callable && (remaining == std::string::npos ||
                                          expression[remaining] != '(');
    const bool no_arguments =
        callable &&
        std::all_of(candidate.overloads.begin(), candidate.overloads.end(),
                    [&](const auto* function) {
                      return !function->variadic &&
                             function->parameter_types.size() ==
                                 (member ? 1u : 0u);
                    });
    std::size_t cursor_after_name = 0;
    if (insert_call) {
      if (no_arguments) {
        cursor_after_name = 2;
      } else {
        cursor_after_name = 1;
      }
    }
    if (insert_call && !member) {
      const auto constructors =
          make_constructor_completions(name, candidate.constructors);
      if (!constructors.empty()) {
        for (const auto& constructor : constructors) {
          auto overload_item = item;
          overload_item.label = constructor.label;
          overload_item.signatures = {constructor.signature};
          overload_item.edit = {edit_start, edit_end, constructor.text,
                                edit_start + constructor.cursor,
                                constructor.snippet};
          items.push_back(std::move(overload_item));
        }
        continue;
      }
    }
    auto edit_text = name + (insert_call ? "()" : "");
    auto edit_cursor = edit_start + utf16_length(name) + cursor_after_name;
    item.edit = {edit_start, edit_end, std::move(edit_text), edit_cursor,
                 std::nullopt};
    items.push_back(std::move(item));
  }
  return items;
}

}  // namespace choreo::expression::completion::detail
