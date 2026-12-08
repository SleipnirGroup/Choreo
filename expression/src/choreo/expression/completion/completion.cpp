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

Result CompleteExpression(const Request& request, const Catalog& catalog) {
  Result result;
  // Convert the cursor to a byte offset, then find the entire token to replace.
  // In "2.5m", only "m" is the completion token, not the numeric prefix.
  const auto cursor = detail::ByteOffset(request.expression, request.cursor);
  const auto token = detail::FindToken(request.expression, cursor);
  // A cursor inside a quoted literal does not complete expression identifiers.
  if (detail::BalanceSource(
          std::string_view{request.expression}.substr(0, cursor))
          .literal) {
    return result;
  }
  // Pick a marker absent from the source so an existing identifier cannot be
  // mistaken for the cursor during tree traversal.
  const auto cursorIdentifier = detail::CursorIdentifier(request.expression);
  const detail::Types types{catalog, cursorIdentifier};
  // Diagnose the original expression separately from the synthetic tree;
  // recovery must not turn a malformed draft into a valid diagnostic result.
  try {
    const auto tree =
        SyntaxTree::parse(request.expression, detail::ParserOptions(catalog));
    detail::ArgumentDiagnostic(tree.root(), types, catalog,
                               result.argumentDiagnostic);
  } catch (const chaiscript::exception::eval_error& error) {
    result.syntaxDiagnostic =
        describe_parse_error(request.expression, error).message;
  }
  std::string source;
  const auto tree = detail::Recover(source, request, token, cursorIdentifier,
                                    catalog, result.syntaxDiagnostic);
  if (!tree) {
    return result;
  }
  const auto context = detail::FindCursorContext(*tree, cursorIdentifier);
  if (!context) {
    return result;
  }
  const auto* member = context->member;
  const auto& call = context->call;
  const auto argumentIndex = context->argumentIndex;
  // Filter signatures using the receiver and arguments before the cursor,
  // then derive both signature help and expected types for candidate ranking.
  std::vector<const Function*> signatures;
  std::vector<std::string> expected;
  if (call) {
    signatures = types.Overloads(*call);
    const auto offset = call->ArgumentOffset();
    std::erase_if(signatures, [&](const auto* function) {
      if (!function->variadic &&
          function->parameterTypes.size() <= argumentIndex + offset) {
        return true;
      }
      for (std::size_t index = 0; index < argumentIndex; ++index) {
        if (!function->variadic &&
            !detail::AcceptsArgument(*function, index, offset,
                                     types.Infer(*call->arguments[index]),
                                     catalog)) {
          return true;
        }
      }
      return false;
    });
    result.signatures =
        detail::FormatSignatures(detail::Readable(signatures), offset);
    result.activeParameter = argumentIndex;
    if (call->arguments[argumentIndex]->identifier == detail::Kind::Id) {
      for (const auto* function : signatures) {
        if (function->parameterTypes.size() > argumentIndex + offset) {
          expected.push_back(function->parameterTypes[argumentIndex + offset]);
        }
      }
    }
  } else if (request.expected) {
    expected.push_back(request.expected->name);
  }
  // Restrict unit suggestions only when all relevant quantity overloads agree
  // on a known dimension; ambiguous or unknown dimensions remain unfiltered.
  std::optional<Type> unitDimension;
  for (const auto* function : signatures) {
    const auto offset = call->ArgumentOffset();
    if (function->parameterTypes.size() <= argumentIndex + offset) {
      continue;
    }
    const auto type = detail::Canonical(
        {function->parameterTypes[argumentIndex + offset], {}}, catalog);
    if (type.name != "Quantity") {
      continue;
    }
    if (!type.dimension || (unitDimension && unitDimension != type)) {
      unitDimension.reset();
      break;
    }
    unitDimension = type;
  }
  if (!call && request.expected) {
    unitDimension = detail::Canonical(*request.expected, catalog);
  }
  // "field.<cursor>" completes a namespace when catalog variables have that
  // prefix. Otherwise, infer the receiver's type for geometry member calls.
  std::string namespacePrefix;
  std::optional<Type> receiver;
  if (member) {
    const auto children = member->get_children();
    std::string name;
    if (detail::MemberPath(children[0].get(), name) &&
        std::any_of(catalog.variables.begin(), catalog.variables.end(),
                    [&](const auto& variable) {
                      return variable.first.starts_with(name + ".");
                    })) {
      namespacePrefix = name + ".";
    } else {
      receiver = types.Infer(children[0].get());
      const auto span = tree->span(children[0].get());
      result.receiver = source.substr(span.begin, span.end - span.begin);
    }
  }
  // Automatic completion stays quiet on an empty non-member prefix.
  const auto typedPrefix = namespacePrefix + token.prefix;
  if (!request.manual && token.prefix.empty() && !member) {
    return result;
  }
  const detail::CandidateContext candidateContext{
      typedPrefix,          member != nullptr, !namespacePrefix.empty(),
      context->unitContext, call.has_value(),  receiver,
      unitDimension,        expected};
  const auto candidates =
      detail::SelectCandidates(request, catalog, candidateContext);
  if (candidates.empty()) {
    return result;
  }
  // Namespace edits replace the entire qualified path rather than just the
  // token; formatting converts these byte offsets back to UTF-16.
  auto replacementStart = token.start;
  if (!namespacePrefix.empty()) {
    replacementStart = tree->span(*member).begin;
  }
  result.items = detail::FormatItems(candidates, request.expression,
                                     replacementStart, token.end);
  return result;
}

}  // namespace choreo::expression::completion
