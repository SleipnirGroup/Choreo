// Copyright (c) Choreo contributors

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "format.hpp"

namespace choreo::expression::completion::detail {

struct CandidateContext {
  const std::string& prefix;
  bool member;
  bool namespace_member;
  bool unit_context;
  bool in_call;
  const std::optional<Type>& receiver;
  const std::optional<Type>& unit_dimension;
  const std::vector<std::string>& expected;
};

/// Hide numeric overloads when the same parameter list has Quantity in their
/// place. Keep numeric-only overloads visible.
///
/// @param functions Catalog overloads to filter.
/// @return Overloads retained for display.
std::vector<const Function*> readable(
    const std::vector<const Function*>& functions);

/// Select and rank completion candidates without formatting their edits.
///
/// @param request Completion request.
/// @param catalog Declarations available for completion.
/// @param context Cursor and type information used to select candidates.
/// @return Selected candidates in display order.
std::vector<Candidate> select_candidates(const Request& request,
                                         const Catalog& catalog,
                                         const CandidateContext& context);

}  // namespace choreo::expression::completion::detail
