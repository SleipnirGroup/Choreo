// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <choreo/expression/completion/completion.hpp>
#include <choreo/expression/syntax.hpp>

namespace choreo::expression::completion::detail {

using Node = chaiscript::AST_Node;
using Kind = chaiscript::AST_Node_Type;

struct Call {
  std::string name;
  const Node* receiver = nullptr;
  std::vector<const Node*> arguments;

  /// @return Number of catalog parameters occupied by the receiver.
  std::size_t argument_offset() const { return receiver ? 1u : 0u; }
};

struct Token {
  std::size_t start;
  std::size_t end;
  std::string prefix;
};

struct Balance {
  std::string closers;
  bool literal = false;
};

struct CursorContext {
  const Node* member = nullptr;
  std::optional<Call> call;
  std::size_t argument_index = 0;
  bool unit_context = false;
};

/// Recognize characters that can belong to a completion token. The full token
/// is replaced, but only the portion before the cursor is used for matching.
///
/// @param character Byte to classify.
/// @return Whether the byte can belong to a completion identifier.
bool identifier(char character);

/// @param source Expression to scan.
/// @param cursor Cursor byte offset.
/// @return Token replacement bounds and prefix before the cursor.
Token find_token(std::string_view source, std::size_t cursor);

/// Scan the draft without parsing it. Track whether the end is inside a
/// quoted string and collect matching closers for unfinished calls or arrays.
///
/// @param source Draft expression or prefix to scan.
/// @return Missing closing delimiters and whether the end is inside a literal.
Balance balance_source(std::string_view source);

/// Supply the parser with the host's unit names so adjacent units are
/// interpreted using the current catalog.
///
/// @param catalog Catalog that must outlive use of the returned options.
/// @return Parser options configured for the catalog.
ParseOptions parser_options(const Catalog& catalog);

/// @param source Original expression.
/// @return A synthetic cursor identifier absent from the source.
std::string cursor_identifier(std::string_view source);

/// @param source Receives the synthetic source used for the recovered parse.
/// @param request Original completion request.
/// @param token Token to replace with the marker.
/// @param cursor Synthetic cursor identifier.
/// @param catalog Catalog used by the parser.
/// @param diagnostic Receives the recovery parse error on failure.
/// @return A recovered syntax tree, or std::nullopt on parse failure.
std::optional<SyntaxTree> recover(std::string& source, const Request& request,
                                  const Token& token, std::string_view cursor,
                                  const Catalog& catalog,
                                  std::optional<std::string>& diagnostic);

/// @param tree Recovered syntax tree.
/// @param cursor Synthetic cursor identifier.
/// @return Cursor context with pointers into the tree, or std::nullopt if the
///         marker is absent.
std::optional<CursorContext> find_cursor_context(const SyntaxTree& tree,
                                                 std::string_view cursor);

/// Recover a qualified identifier such as "field.origin" from nested dot
/// nodes. Calls and other expressions are not qualified variable paths.
///
/// @param node Expression to inspect.
/// @param path Receives the qualified path on success; may change on failure.
/// @return Whether the node represents a qualified identifier.
bool member_path(const Node& node, std::string& path);

/// Interpret a free call, dot call, or bare dot member as a call.
///
/// @param node Expression to inspect.
/// @return The call and pointers into the tree, or std::nullopt if unsupported.
std::optional<Call> read_call(const Node& node);

/// Locate the synthetic cursor identifier without relying on source spans in a
/// recovered parse.
///
/// @param node Root of the subtree to search.
/// @param cursor Synthetic cursor identifier.
/// @return Whether the subtree contains the cursor identifier.
bool contains_cursor(const Node& node, std::string_view cursor);

}  // namespace choreo::expression::completion::detail
