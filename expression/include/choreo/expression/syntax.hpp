// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <chaiscript/chaiscript.hpp>

namespace choreo::expression {

struct ParseOptions {
  std::function<bool(std::string_view)> isUnit;
  std::map<std::string, std::string> functionAliases;
};

struct SourceSpan {
  std::size_t begin;
  std::size_t end;
};

struct Diagnostic {
  std::string message;
  std::optional<std::size_t> offset;
};

namespace detail {

inline std::optional<std::size_t> SourceOffset(
    std::string_view source, const chaiscript::File_Position& position) {
  if (position.line <= 0 || position.column <= 0) {
    return std::nullopt;
  }
  std::size_t offset = 0;
  for (int line = 1; line < position.line; ++line) {
    const auto newline = source.find('\n', offset);
    if (newline == std::string_view::npos) {
      return std::nullopt;
    }
    offset = newline + 1;
  }
  const auto endOfLine = source.find('\n', offset);
  offset += static_cast<std::size_t>(position.column - 1);
  if (offset > source.size() ||
      (endOfLine != std::string_view::npos && offset > endOfLine)) {
    return std::nullopt;
  }
  return offset;
}

}  // namespace detail

class SyntaxTree {
 public:
  static SyntaxTree Parse(std::string source, ParseOptions options = {}) {
    Parser parser;
    if (options.isUnit) {
      parser.set_expression_units(options.isUnit);
    }
    parser.set_expression_function_aliases(options.functionAliases);
    auto root = parser.parse(source, "expression");
    return SyntaxTree{std::move(source), std::move(options), std::move(root)};
  }

  const chaiscript::AST_Node& Root() const { return *m_root; }
  const std::string& Print() const { return m_source; }

  SourceSpan Span(const chaiscript::AST_Node& node) const {
    if (!Contains(*m_root, &node)) {
      throw std::invalid_argument("node does not belong to this syntax tree");
    }
    const auto begin = Offset(node.start());
    const auto end = Offset(node.end());
    if (end < begin) {
      throw std::invalid_argument("invalid syntax node source span");
    }
    return {begin, end};
  }

  SyntaxTree Replace(const chaiscript::AST_Node& node,
                     std::string replacement) const {
    auto replacementTree = Parse(std::move(replacement), m_options);
    if (replacementTree.Root().get_children().size() != 1 ||
        node.identifier == chaiscript::AST_Node_Type::File ||
        node.identifier == chaiscript::AST_Node_Type::Arg_List) {
      throw std::invalid_argument(
          "replacement must be a single expression node");
    }
    const auto span = Span(node);
    auto source = m_source;
    source.replace(span.begin, span.end - span.begin,
                   "(" + replacementTree.Print() + ")");
    return Parse(std::move(source), m_options);
  }

  chaiscript::Boxed_Value Evaluate(chaiscript::ChaiScript_Basic& engine) const {
    return engine.eval(*m_root);
  }

 private:
  using Parser =
      chaiscript::parser::ChaiScript_Parser<chaiscript::eval::Noop_Tracer,
                                            chaiscript::optimizer::No_Optimizer,
                                            512, true, true>;

  SyntaxTree(std::string source, ParseOptions options,
             chaiscript::AST_NodePtr root)
      : m_source{std::move(source)},
        m_options{std::move(options)},
        m_root{std::move(root)} {}

  static bool Contains(const chaiscript::AST_Node& root,
                       const chaiscript::AST_Node* target) {
    if (&root == target) {
      return true;
    }
    for (const auto& child : root.get_children()) {
      if (Contains(child.get(), target)) {
        return true;
      }
    }
    return false;
  }

  std::size_t Offset(const chaiscript::File_Position& position) const {
    auto offset = detail::SourceOffset(m_source, position);
    if (!offset) {
      throw std::invalid_argument("invalid syntax node source location");
    }
    return *offset;
  }

  std::string m_source;
  ParseOptions m_options;
  chaiscript::AST_NodePtr m_root;
};

inline Diagnostic DescribeParseError(
    std::string_view source, const chaiscript::exception::eval_error& error) {
  return {error.reason, detail::SourceOffset(source, error.start_position)};
}

}  // namespace choreo::expression
