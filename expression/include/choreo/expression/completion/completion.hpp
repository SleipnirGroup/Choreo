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

/// Base-unit names shared by completion declarations and expression analysis.
inline constexpr std::array<std::string_view, 10> dimension_base_units{
    "meter", "kilogram", "second",   "ampere", "kelvin",
    "mole",  "candela",  "currency", "count",  "radian"};

/// Return whether name is a supported base-unit name.
constexpr bool is_dimension_base_unit(std::string_view name) {
  for (const auto unit : dimension_base_units) {
    if (unit == name) {
      return true;
    }
  }
  return false;
}

/// Base-unit names and their integer exponents.
using Dimension = std::map<std::string, int>;

/// A declared type. A missing dimension is unknown; an empty one is
/// dimensionless.
struct Type {
  std::string name;
  std::optional<Dimension> dimension;
  bool operator==(const Type&) const = default;
};

/// A declared overload. Methods include the receiver as their first parameter.
struct Function {
  std::string name;
  std::string return_type;
  std::vector<std::string> parameter_types;
  bool variadic = false;
  /// Optional display and snippet names, one per parameter.
  std::vector<std::string> parameter_names;
  /// Distinguishes getters such as pose.Rotation() from Rotation constructors.
  bool is_method = false;
};

/// Host declarations and overloads, without evaluated variable values.
/// Type entries map aliases such as Length to their canonical type and
/// dimension.
struct Catalog {
  std::map<std::string, Type> variables;
  std::map<std::string, Type> units;
  std::map<std::string, Type> types;
  std::vector<Function> functions;
};

/// An expression and context for a completion request.
struct Request {
  std::string expression;
  /// Cursor and edit positions use UTF-16 code units, as in browser inputs and
  /// LSP.
  std::size_t cursor = 0;
  /// Explicit requests may show suggestions suppressed during automatic typing.
  bool manual = false;
  /// Expected result type when the expression is not inside a function
  /// argument.
  std::optional<Type> expected;
};

/// Replace [start, end) and move the caret to cursor in the resulting text.
/// All three positions are absolute UTF-16 code-unit offsets.
struct Edit {
  std::size_t start;
  std::size_t end;
  std::string text;
  std::size_t cursor;
  /// Optional LSP snippet to use instead of plain text.
  std::optional<std::string> snippet_text;
};

/// A completion candidate and the edit that inserts it.
struct Item {
  std::string label;
  std::string kind;
  std::string detail;
  std::vector<std::string> signatures;
  Edit edit;
};

/// A callable signature for display in signature help.
struct Signature {
  std::string name;
  std::string return_type;
  std::vector<std::string> parameter_types;
  bool variadic;
  std::vector<std::string> parameter_names;
};

/// Completion results and static diagnostics; runtime diagnostics belong to
/// the host.
struct Result {
  std::vector<Item> items;
  std::vector<Signature> signatures;
  std::optional<std::size_t> active_parameter;
  std::optional<std::string> argument_diagnostic;
  std::optional<std::string> syntax_diagnostic;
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
Result complete_expression(const Request& request, const Catalog& catalog);

}  // namespace choreo::expression::completion
