// Copyright (c) Choreo contributors

#include "choreo/expression/completion/completion.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <choreo/expression/syntax.hpp>

#include "candidates.hpp"
#include "context.hpp"
#include "format.hpp"
#include "types.hpp"
#include "utf.hpp"

namespace choreo::expression::completion {

Result complete_expression(const Request& request, const Catalog& catalog) {
  Result result;
  // Convert the cursor to a byte offset, then find the entire token to replace.
  // In "2.5m", only "m" is the completion token, not the numeric prefix.
  const auto cursor = detail::byte_offset(request.expression, request.cursor);
  const auto token = detail::find_token(request.expression, cursor);
  // A cursor inside a quoted literal does not complete expression identifiers.
  if (detail::balance_source(
          std::string_view{request.expression}.substr(0, cursor))
          .literal) {
    return result;
  }
  // Pick a marker absent from the source so an existing identifier cannot be
  // mistaken for the cursor during tree traversal.
  const auto cursor_identifier = detail::cursor_identifier(request.expression);
  const detail::Types types{catalog, cursor_identifier};
  // Diagnose the original expression separately from the synthetic tree;
  // recovery must not turn a malformed draft into a valid diagnostic result.
  try {
    const auto tree =
        SyntaxTree::parse(request.expression, detail::parser_options(catalog));
    detail::argument_diagnostic(tree.root(), types, catalog,
                                result.argument_diagnostic);
  } catch (const chaiscript::exception::eval_error& error) {
    result.syntax_diagnostic =
        describe_parse_error(request.expression, error).message;
  }
  std::string source;
  const auto tree = detail::recover(source, request, token, cursor_identifier,
                                    catalog, result.syntax_diagnostic);
  if (!tree) {
    return result;
  }
  const auto context = detail::find_cursor_context(*tree, cursor_identifier);
  if (!context) {
    return result;
  }
  const auto* member = context->member;
  const auto& call = context->call;
  const auto argument_index = context->argument_index;
  // Filter signatures using the receiver and arguments before the cursor,
  // then derive both signature help and expected types for candidate ranking.
  std::vector<const Function*> signatures;
  std::vector<std::string> expected;
  if (call) {
    signatures = types.overloads(*call);
    const auto offset = call->argument_offset();
    std::erase_if(signatures, [&](const auto* function) {
      if (!function->variadic &&
          function->parameter_types.size() <= argument_index + offset) {
        return true;
      }
      for (std::size_t index = 0; index < argument_index; ++index) {
        if (!function->variadic &&
            !detail::accepts_argument(*function, index, offset,
                                      types.infer(*call->arguments[index]),
                                      catalog)) {
          return true;
        }
      }
      return false;
    });
    result.signatures =
        detail::format_signatures(detail::readable(signatures), offset);
    result.active_parameter = argument_index;
    if (call->arguments[argument_index]->identifier == detail::Kind::Id) {
      for (const auto* function : signatures) {
        if (function->parameter_types.size() > argument_index + offset) {
          expected.push_back(
              function->parameter_types[argument_index + offset]);
        }
      }
    }
  } else if (request.expected) {
    expected.push_back(request.expected->name);
  }
  // Restrict unit suggestions only when all relevant quantity overloads agree
  // on a known dimension; ambiguous or unknown dimensions remain unfiltered.
  std::optional<Type> unit_dimension;
  for (const auto* function : signatures) {
    const auto offset = call->argument_offset();
    if (function->parameter_types.size() <= argument_index + offset) {
      continue;
    }
    const auto type = detail::canonical(
        {function->parameter_types[argument_index + offset], {}}, catalog);
    if (type.name != "Quantity") {
      continue;
    }
    if (!type.dimension || (unit_dimension && unit_dimension != type)) {
      unit_dimension.reset();
      break;
    }
    unit_dimension = type;
  }
  if (!call && request.expected) {
    unit_dimension = detail::canonical(*request.expected, catalog);
  }
  // "field.<cursor>" completes a namespace when catalog variables have that
  // prefix. Otherwise, infer the receiver's type for geometry member calls.
  std::string namespace_prefix;
  std::optional<Type> receiver;
  if (member) {
    const auto children = member->get_children();
    std::string name;
    if (detail::member_path(children[0].get(), name) &&
        std::any_of(catalog.variables.begin(), catalog.variables.end(),
                    [&](const auto& variable) {
                      return variable.first.starts_with(name + ".");
                    })) {
      namespace_prefix = name + ".";
    } else {
      receiver = types.infer(children[0].get());
      const auto span = tree->span(children[0].get());
      result.receiver = source.substr(span.begin, span.end - span.begin);
    }
  }
  // Automatic completion stays quiet on an empty non-member prefix.
  const auto typed_prefix = namespace_prefix + token.prefix;
  if (!request.manual && token.prefix.empty() && !member) {
    return result;
  }
  const detail::CandidateContext candidate_context{
      typed_prefix,          member != nullptr, !namespace_prefix.empty(),
      context->unit_context, call.has_value(),  receiver,
      unit_dimension,        expected};
  const auto candidates =
      detail::select_candidates(request, catalog, candidate_context);
  if (candidates.empty()) {
    return result;
  }
  // Namespace edits replace the entire qualified path rather than just the
  // token; formatting converts these byte offsets back to UTF-16.
  auto replacement_start = token.start;
  if (!namespace_prefix.empty()) {
    replacement_start = tree->span(*member).begin;
  }
  result.items = detail::format_items(candidates, request.expression,
                                      replacement_start, token.end);
  return result;
}

}  // namespace choreo::expression::completion
