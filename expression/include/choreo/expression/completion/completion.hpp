// Copyright (c) Choreo contributors

#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace choreo::expression::completion {

// Base-unit names shared by completion declarations and expression analysis.
inline constexpr std::array<std::string_view, 10> kDimensionBaseUnits{
    "meter", "kilogram", "second",   "ampere", "kelvin",
    "mole",  "candela",  "currency", "count",  "radian"};

constexpr bool IsDimensionBaseUnit(std::string_view name) {
  for (const auto unit : kDimensionBaseUnits) {
    if (unit == name) {
      return true;
    }
  }
  return false;
}

using Dimension = std::map<std::string, int>;

// A missing dimension is unknown; an empty dimension is dimensionless.
struct Type {
  std::string name;
  std::optional<Dimension> dimension;
  bool operator==(const Type&) const = default;
};

// Method overloads include the receiver as their first parameter.
struct Function {
  std::string name;
  std::string returnType;
  std::vector<std::string> parameterTypes;
  bool variadic = false;
  // Optional display and snippet names, one per parameter.
  std::vector<std::string> parameterNames;
  // Distinguishes getters such as pose.Rotation() from Rotation constructors.
  bool isMethod = false;
};

// The host supplies declarations and overloads, not evaluated variable values.
// Type entries map names such as Length to their canonical type and dimension.
struct Catalog {
  std::map<std::string, Type> variables;
  std::map<std::string, Type> units;
  std::map<std::string, Type> types;
  std::vector<Function> functions;
};

struct Request {
  std::string expression;
  // Cursor and edit positions use UTF-16 code units, as in browser inputs and
  // LSP.
  std::size_t cursor = 0;
  // Explicit requests may show suggestions suppressed during automatic typing.
  bool manual = false;
  // Expected result type when the expression is not inside a function argument.
  std::optional<Type> expected;
};

// Replace [start, end) and move the caret to cursor in the resulting text.
// All three positions are absolute UTF-16 code-unit offsets.
struct Edit {
  std::size_t start;
  std::size_t end;
  std::string text;
  std::size_t cursor;
  std::optional<std::string> snippetText;
};

struct Item {
  std::string label;
  std::string kind;
  std::string detail;
  std::vector<std::string> signatures;
  Edit edit;
};

struct Signature {
  std::string name;
  std::string returnType;
  std::vector<std::string> parameterTypes;
  bool variadic;
  std::vector<std::string> parameterNames;
};

// Diagnostics describe syntax and statically inferred argument mismatches;
// runtime evaluation and its diagnostics belong to the host.
struct Result {
  std::vector<Item> items;
  std::vector<Signature> signatures;
  std::optional<std::size_t> activeParameter;
  std::optional<std::string> argumentDiagnostic;
  std::optional<std::string> syntaxDiagnostic;
  std::optional<std::string> receiver;
};

/// Compute completion items, signature help, and static diagnostics without
/// evaluating the expression.
///
/// @param request Expression, UTF-16 cursor position, and completion options.
/// @param catalog Declarations and overloads available for completion.
/// @return Completion results and any syntax or argument diagnostic.
/// @throws std::invalid_argument If the cursor is outside the expression or
///         splits a UTF-16 surrogate pair.
Result CompleteExpression(const Request& request, const Catalog& catalog);

}  // namespace choreo::expression::completion
