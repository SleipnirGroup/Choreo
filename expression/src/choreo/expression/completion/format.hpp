// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <choreo/expression/completion/completion.hpp>

namespace choreo::expression::completion::detail {

enum class CandidateKind { variable, unit, function, method };

// Pointers refer to declarations in the catalog supplied to
// complete_expression.
struct Candidate {
  std::string name;
  CandidateKind kind;
  const Type* type = nullptr;
  std::vector<const Function*> overloads;
  std::vector<const Function*> display_overloads;
  std::vector<const Function*> constructors;
};

/// Format the selected signatures for the active call.
///
/// @param functions Overloads selected for display.
/// @param offset Number of leading parameters to omit, such as a receiver.
/// @return Signature help entries.
std::vector<Signature> format_signatures(
    const std::vector<const Function*>& functions, std::size_t offset);

/// Format a known argument type mismatch.
///
/// @param name Call name.
/// @param index Zero-based argument index, excluding the receiver.
/// @param expected Parameter type names accepted by the remaining overloads.
/// @param actual Inferred argument type.
/// @return Diagnostic describing the mismatch.
std::string format_argument_diagnostic(std::string_view name, std::size_t index,
                                       const std::set<std::string>& expected,
                                       const Type& actual);

/// Format selected candidates as completion items and replacement edits.
///
/// @param candidates Candidates in their desired display order.
/// @param expression Original UTF-8 expression.
/// @param start Inclusive byte offset of the replacement.
/// @param end Exclusive byte offset of the replacement.
/// @return Formatted completion items in candidate order.
std::vector<Item> format_items(const std::vector<Candidate>& candidates,
                               std::string_view expression, std::size_t start,
                               std::size_t end);

}  // namespace choreo::expression::completion::detail
