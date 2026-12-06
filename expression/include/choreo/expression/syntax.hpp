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
  std::function<bool(std::string_view)> is_unit;
  std::map<std::string, std::string> function_aliases;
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

inline std::optional<std::size_t> source_offset(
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
  const auto end_of_line = source.find('\n', offset);
  offset += static_cast<std::size_t>(position.column - 1);
  if (offset > source.size() ||
      (end_of_line != std::string_view::npos && offset > end_of_line)) {
    return std::nullopt;
  }
  return offset;
}

}  // namespace detail

class SyntaxTree {
 public:
  static SyntaxTree parse(std::string source, ParseOptions options = {}) {
    Parser parser;
    if (options.is_unit) {
      parser.set_expression_units(options.is_unit);
    }
    parser.set_expression_function_aliases(options.function_aliases);
    auto root = parser.parse(source, "expression");
    return SyntaxTree{std::move(source), std::move(options), std::move(root)};
  }

  const chaiscript::AST_Node& root() const { return *m_root; }
  const std::string& print() const { return m_source; }

  SourceSpan span(const chaiscript::AST_Node& node) const {
    if (!contains(*m_root, &node)) {
      throw std::invalid_argument("node does not belong to this syntax tree");
    }
    const auto begin = offset(node.start());
    const auto end = offset(node.end());
    if (end < begin) {
      throw std::invalid_argument("invalid syntax node source span");
    }
    return {begin, end};
  }

  SyntaxTree replace(const chaiscript::AST_Node& node,
                     std::string replacement) const {
    auto replacement_tree = parse(std::move(replacement), m_options);
    if (replacement_tree.root().get_children().size() != 1 ||
        node.identifier == chaiscript::AST_Node_Type::File ||
        node.identifier == chaiscript::AST_Node_Type::Arg_List) {
      throw std::invalid_argument(
          "replacement must be a single expression node");
    }
    const auto source_span = span(node);
    auto source = m_source;
    source.replace(source_span.begin, source_span.end - source_span.begin,
                   "(" + replacement_tree.print() + ")");
    return parse(std::move(source), m_options);
  }

  chaiscript::Boxed_Value evaluate(chaiscript::ChaiScript_Basic& engine) const {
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

  static bool contains(const chaiscript::AST_Node& root,
                       const chaiscript::AST_Node* target) {
    if (&root == target) {
      return true;
    }
    for (const auto& child : root.get_children()) {
      if (contains(child.get(), target)) {
        return true;
      }
    }
    return false;
  }

  std::size_t offset(const chaiscript::File_Position& position) const {
    auto offset = detail::source_offset(m_source, position);
    if (!offset) {
      throw std::invalid_argument("invalid syntax node source location");
    }
    return *offset;
  }

  std::string m_source;
  ParseOptions m_options;
  chaiscript::AST_NodePtr m_root;
};

inline Diagnostic describe_parse_error(
    std::string_view source, const chaiscript::exception::eval_error& error) {
  return {error.reason, detail::source_offset(source, error.start_position)};
}

}  // namespace choreo::expression
