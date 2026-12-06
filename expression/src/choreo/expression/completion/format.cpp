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

std::string DimensionLabel(Dimension dimension) {
  Normalize(dimension);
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

std::string SignatureLabel(const Function& function, std::size_t offset) {
  std::string label = function.name + "(";
  for (std::size_t index = offset; index < function.parameterTypes.size();
       ++index) {
    if (index != offset) {
      label += ", ";
    }
    if (HasParameterNames(function)) {
      label += function.parameterNames[index] + ": ";
    }
    label += function.parameterTypes[index];
  }
  if (function.variadic) {
    label += function.parameterTypes.size() > offset ? ", ..." : "...";
  }
  return label + ") -> " + function.returnType;
}

std::string DefaultArgument(std::string_view name, std::string_view type) {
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

std::string EscapeSnippetText(std::string_view text) {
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

std::string ConstructorOptionLabel(const Function& function,
                                   bool includeTypes = false) {
  std::string label = function.name + "(";
  for (std::size_t index = 0; index < function.parameterTypes.size(); ++index) {
    if (index != 0) {
      label += ", ";
    }
    if (HasParameterNames(function)) {
      label += function.parameterNames[index];
      if (includeTypes) {
        label += ": " + function.parameterTypes[index];
      }
    } else {
      label += function.parameterTypes[index];
    }
  }
  return label + ")";
}

std::vector<ConstructorCompletion> MakeConstructorCompletions(
    std::string_view name, const std::vector<const Function*>& overloads) {
  std::map<std::string, std::size_t> labelCounts;
  for (const auto* function : overloads) {
    ++labelCounts[ConstructorOptionLabel(*function)];
  }
  // Build both a plain-text insertion and an LSP snippet for each distinct
  // constructor signature. Parameter types disambiguate duplicate labels.
  std::vector<ConstructorCompletion> completions;
  for (const auto* function : overloads) {
    std::string arguments;
    std::string snippetArguments;
    std::size_t cursor = Utf16Length(name) + 2;
    for (std::size_t index = 0; index < function->parameterTypes.size();
         ++index) {
      const auto parameterName =
          HasParameterNames(*function)
              ? std::string_view(function->parameterNames[index])
              : std::string_view{};
      const auto value =
          DefaultArgument(parameterName, function->parameterTypes[index]);
      if (index != 0) {
        arguments += ", ";
        snippetArguments += ", ";
      } else {
        cursor = Utf16Length(name) + 1 + Utf16Length(value);
      }
      arguments += value;
      snippetArguments += "${" + std::to_string(index + 1) + ":" +
                          EscapeSnippetText(value) + "}";
    }
    const auto label = ConstructorOptionLabel(*function);
    completions.push_back(
        {std::string(name) + "(" + arguments + ")",
         std::string(name) + "(" + snippetArguments + ")$0", cursor,
         ConstructorOptionLabel(*function, labelCounts[label] > 1),
         SignatureLabel(*function, 0)});
  }
  return completions;
}

}  // namespace

std::vector<Signature> FormatSignatures(
    const std::vector<const Function*>& functions, std::size_t offset) {
  std::vector<Signature> signatures;
  for (const auto* function : functions) {
    std::vector<std::string> parameterNames;
    if (HasParameterNames(*function)) {
      parameterNames.assign(function->parameterNames.begin() + offset,
                            function->parameterNames.end());
    }
    signatures.push_back({function->name,
                          function->returnType,
                          {function->parameterTypes.begin() + offset,
                           function->parameterTypes.end()},
                          function->variadic,
                          std::move(parameterNames)});
  }
  return signatures;
}

std::string FormatArgumentDiagnostic(std::string_view name, std::size_t index,
                                     const std::set<std::string>& expected,
                                     const Type& actual) {
  std::string label;
  for (const auto& parameter : expected) {
    label += (label.empty() ? "" : " or ") + parameter;
  }
  return std::string{name} + " argument " + std::to_string(index + 1) +
         ": expected " + label + ", but this expression produces " +
         (actual.dimension ? DimensionLabel(*actual.dimension) : actual.name) +
         ".";
}

std::vector<Item> FormatItems(const std::vector<Candidate>& candidates,
                              std::string_view expression, std::size_t start,
                              std::size_t end) {
  std::vector<Item> items;
  const auto remaining = expression.find_first_not_of(" \t\r\n", end);
  const auto editStart = Utf16Length(expression.substr(0, start));
  const auto editEnd = Utf16Length(expression.substr(0, end));
  for (const auto& candidate : candidates) {
    const auto& name = candidate.name;
    const bool callable = candidate.kind == CandidateKind::kFunction ||
                          candidate.kind == CandidateKind::kMethod;
    const bool member = candidate.kind == CandidateKind::kMethod;
    Item item{name};
    if (candidate.kind == CandidateKind::kVariable) {
      const auto& type = *candidate.type;
      item.kind = "Variable";
      item.detail =
          type.name +
          (type.dimension ? ", " + DimensionLabel(*type.dimension) : "");
    } else if (candidate.kind == CandidateKind::kUnit) {
      const auto& type = *candidate.type;
      item.kind = "Unit";
      item.detail =
          type.dimension ? DimensionLabel(*type.dimension) : type.name;
    } else {
      item.kind = member ? "Method" : "Function";
      std::set<std::string> returnTypes;
      for (const auto* function : candidate.overloads) {
        returnTypes.insert(function->returnType);
        if (!member && function->returnType == name) {
          item.kind = "Constructor";
        }
      }
      for (const auto& returnType : returnTypes) {
        item.detail += (item.detail.empty() ? "" : " | ") + returnType;
      }
      for (const auto* function : candidate.displayOverloads) {
        item.signatures.push_back(SignatureLabel(*function, member ? 1 : 0));
      }
    }
    const bool insertCall = callable && (remaining == std::string::npos ||
                                         expression[remaining] != '(');
    const bool noArguments =
        callable &&
        std::all_of(candidate.overloads.begin(), candidate.overloads.end(),
                    [&](const auto* function) {
                      return !function->variadic &&
                             function->parameterTypes.size() ==
                                 (member ? 1u : 0u);
                    });
    std::size_t cursorAfterName = 0;
    if (insertCall) {
      if (noArguments) {
        cursorAfterName = 2;
      } else {
        cursorAfterName = 1;
      }
    }
    if (insertCall && !member) {
      const auto constructors =
          MakeConstructorCompletions(name, candidate.constructors);
      if (!constructors.empty()) {
        for (const auto& constructor : constructors) {
          auto overloadItem = item;
          overloadItem.label = constructor.label;
          overloadItem.signatures = {constructor.signature};
          overloadItem.edit = {editStart, editEnd, constructor.text,
                               editStart + constructor.cursor,
                               constructor.snippet};
          items.push_back(std::move(overloadItem));
        }
        continue;
      }
    }
    auto editText = name + (insertCall ? "()" : "");
    auto editCursor = editStart + Utf16Length(name) + cursorAfterName;
    item.edit = {editStart, editEnd, std::move(editText), editCursor,
                 std::nullopt};
    items.push_back(std::move(item));
  }
  return items;
}

}  // namespace choreo::expression::completion::detail
