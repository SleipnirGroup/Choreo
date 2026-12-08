// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common.hpp"
#include "context.hpp"

namespace choreo::expression::completion::detail {

/// Resolve catalog aliases such as Length to their canonical type and
/// dimension.
///
/// @param type Type to resolve.
/// @param catalog Catalog containing type aliases.
/// @return Canonical type with its dimension normalized, if present.
Type canonical(Type type, const Catalog& catalog);

/// Check whether a type can match a parameter. Missing type or dimension
/// information remains compatible so potentially valid completions survive.
///
/// @param parameter Declared parameter type name.
/// @param type Inferred argument type, if known.
/// @param catalog Catalog used to resolve type aliases.
/// @return Whether the argument is compatible with the parameter.
bool accepts(std::string_view parameter, const std::optional<Type>& type,
             const Catalog& catalog);

/// @param function Overload to check; non-variadic overloads must contain the
///        parameter at index plus offset.
/// @param index Zero-based explicit argument index.
/// @param offset Number of receiver parameters.
/// @param type Inferred argument type, if known.
/// @param catalog Catalog used to resolve parameter types.
/// @return Whether the overload accepts the argument.
bool accepts_argument(const Function& function, std::size_t index,
                      std::size_t offset, const std::optional<Type>& type,
                      const Catalog& catalog);

// Infer only from syntax and declared catalog types; never evaluate expressions
// or initializers. Ambiguous or incomplete inference returns unknown.
class Types {
 public:
  /// @param catalog Catalog whose declarations are used for inference; it must
  ///        outlive this context.
  /// @param cursor Synthetic cursor identifier; its storage must outlive this
  ///        context.
  Types(const Catalog& catalog, std::string_view cursor)
      : m_catalog{catalog}, m_cursor{cursor} {}

  /// Select by name and receiver first. Argument compatibility is applied by
  /// the caller, since completion may be inside an unfinished argument.
  ///
  /// @param call Call whose overloads are sought.
  /// @param depth Current recursion depth, used to limit inference.
  /// @return Name- and receiver-compatible overloads, or an empty list if no
  ///         overload matches or the recursion limit is exceeded.
  std::vector<const Function*> overloads(const Call& call,
                                         unsigned depth = 0) const;

  /// Infer an expression's type without evaluating it.
  ///
  /// @param node Expression subtree to inspect.
  /// @param depth Current recursion depth, used to limit inference.
  /// @return The inferred type, or std::nullopt if it cannot be determined.
  std::optional<Type> infer(const Node& node, unsigned depth = 0) const;

 private:
  const Catalog& m_catalog;
  std::string_view m_cursor;
};

/// Walk parsed calls and narrow their overloads from left to right. Report the
/// first argument whose known type matches none of the remaining overloads;
/// unknown inferred types are deliberately not diagnosed.
///
/// @param node Root of the expression subtree to inspect.
/// @param types Static type inference context.
/// @param catalog Catalog used to resolve parameter types.
/// @param diagnostic Receives the first mismatch; existing values are retained.
void argument_diagnostic(const Node& node, const Types& types,
                         const Catalog& catalog,
                         std::optional<std::string>& diagnostic);

}  // namespace choreo::expression::completion::detail
