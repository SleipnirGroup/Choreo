// Copyright (c) Choreo contributors

// Distributed under the BSD License.

#pragma once

#include <algorithm>
#include <cctype>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "chaiscript_parser.hpp"

namespace chaiscript::parser {

namespace document_detail {

struct Token {
  enum class Kind { identifier, string, symbol, other };
  Kind kind;
  std::string_view text;
  std::size_t start;
  std::size_t end;
  bool terminated = true;
};

inline bool identifier_start(char value) {
  return std::isalpha(static_cast<unsigned char>(value)) != 0 || value == '_';
}

inline bool identifier_continue(char value) {
  return std::isalnum(static_cast<unsigned char>(value)) != 0 || value == '_';
}

inline std::vector<Token> tokenize(std::string_view source) {
  std::vector<Token> result;
  for (std::size_t index = 0; index < source.size();) {
    const auto start = index;
    const char value = source[index];
    if (std::isspace(static_cast<unsigned char>(value))) {
      ++index;
    } else if (value == '/' && index + 1 < source.size() &&
               source[index + 1] == '/') {
      index = source.find('\n', index + 2);
      if (index == std::string_view::npos)
        break;
    } else if (value == '/' && index + 1 < source.size() &&
               source[index + 1] == '*') {
      const auto end = source.find("*/", index + 2);
      if (end == std::string_view::npos) {
        result.push_back(
            {Token::Kind::other, source.substr(start), start, source.size()});
      }
      index = end == std::string_view::npos ? source.size() : end + 2;
    } else if (std::isdigit(static_cast<unsigned char>(value)) ||
               (value == '.' && index + 1 < source.size() &&
                std::isdigit(static_cast<unsigned char>(source[index + 1])))) {
      while (index < source.size() &&
             (std::isdigit(static_cast<unsigned char>(source[index])) ||
              source[index] == '.'))
        ++index;
      if (index < source.size() &&
          (source[index] == 'e' || source[index] == 'E')) {
        auto exponent = index + 1;
        if (exponent < source.size() &&
            (source[exponent] == '+' || source[exponent] == '-'))
          ++exponent;
        const auto digits = exponent;
        while (exponent < source.size() &&
               std::isdigit(static_cast<unsigned char>(source[exponent])))
          ++exponent;
        if (exponent != digits)
          index = exponent;
      }
      result.push_back({Token::Kind::other, source.substr(start, index - start),
                        start, index});
    } else if (identifier_start(value)) {
      ++index;
      while (index < source.size() && identifier_continue(source[index]))
        ++index;
      result.push_back({Token::Kind::identifier,
                        source.substr(start, index - start), start, index});
    } else if (value == '"' || value == '\'') {
      const char quote = value;
      ++index;
      bool closed = false;
      while (index < source.size()) {
        if (source[index] == '\\' && index + 1 < source.size())
          index += 2;
        else if (source[index++] == quote) {
          closed = true;
          break;
        }
      }
      if (!closed) {
        const auto boundary = source.find_first_of(";}", start + 1);
        if (boundary != std::string_view::npos)
          index = boundary;
      }
      result.push_back({Token::Kind::string,
                        source.substr(start, index - start), start, index,
                        closed});
    } else {
      ++index;
      result.push_back(
          {Token::Kind::symbol, source.substr(start, 1), start, index});
    }
  }
  return result;
}

inline std::string mask_comments(std::string_view source) {
  std::string result{source};
  for (std::size_t index = 0; index < result.size();) {
    if (result[index] == '"' || result[index] == '\'') {
      const char quote = result[index++];
      while (index < result.size()) {
        if (result[index] == '\\' && index + 1 < result.size())
          index += 2;
        else if (result[index++] == quote)
          break;
      }
    } else if (result[index] == '/' && index + 1 < result.size() &&
               result[index + 1] == '/') {
      while (index < result.size() && result[index] != '\n')
        result[index++] = ' ';
    } else if (result[index] == '/' && index + 1 < result.size() &&
               result[index + 1] == '*') {
      const auto end = result.find("*/", index + 2);
      const auto limit = end == std::string::npos ? result.size() : end + 2;
      while (index < limit) {
        if (result[index] != '\n' && result[index] != '\r')
          result[index] = ' ';
        ++index;
      }
    } else {
      ++index;
    }
  }
  return result;
}

inline std::string trim(std::string value) {
  const auto first = std::find_if_not(value.begin(), value.end(), [](char ch) {
    return std::isspace(static_cast<unsigned char>(ch)) != 0;
  });
  const auto last = std::find_if_not(value.rbegin(), value.rend(), [](char ch) {
                      return std::isspace(static_cast<unsigned char>(ch)) != 0;
                    }).base();
  return first < last ? std::string{first, last} : std::string{};
}

inline std::optional<std::size_t> source_offset(std::string_view source,
                                                const File_Position& position) {
  if (position.line < 1 || position.column < 1)
    return std::nullopt;
  std::size_t offset = 0;
  for (int line = 1; line < position.line; ++line) {
    const auto newline = source.find('\n', offset);
    if (newline == std::string_view::npos)
      return std::nullopt;
    offset = newline + 1;
  }
  const auto end = source.find('\n', offset);
  offset += static_cast<std::size_t>(position.column - 1);
  if (offset > source.size() || (end != std::string_view::npos && offset > end))
    return std::nullopt;
  return offset;
}

}  // namespace document_detail

struct Document_Declaration {
  std::string namespace_path;
  std::string name;
  std::string type;
  std::string unit;
  bool quantity = false;
  std::string expression;
  std::size_t start = 0;
  std::size_t end = 0;
  std::string error;
  bool expression_error = false;
  std::optional<std::pair<std::size_t, std::size_t>> error_range;
  AST_NodePtr initializer;
};

struct Document_Namespace {
  std::string path;
  std::size_t start;
  std::size_t end;
};

struct Document_AST {
  std::vector<Document_Declaration> declarations;
  std::vector<Document_Namespace> namespaces;
};

/// Parses document declarations without executing them. Errors recover at
/// the next declaration, semicolon or enclosing brace, and retain a name.
class Document_Parser {
 public:
  explicit Document_Parser(std::string_view source,
                           std::function<bool(std::string_view)> is_unit = {})
      : m_source(source),
        m_tokens(document_detail::tokenize(m_source)),
        m_is_unit(std::move(is_unit)) {}

  Document_Parser(const Document_Parser&) = delete;
  Document_Parser& operator=(const Document_Parser&) = delete;
  Document_Parser(Document_Parser&&) = delete;
  Document_Parser& operator=(Document_Parser&&) = delete;

  Document_AST parse() {
    scope("", false);
    return std::move(m_result);
  }

 private:
  using Token = document_detail::Token;

  void error(std::string path, std::size_t start, std::size_t end,
             std::string message) {
    Document_Declaration declaration;
    declaration.namespace_path = std::move(path);
    declaration.start = start;
    declaration.end = end;
    declaration.error = std::move(message);
    m_result.declarations.push_back(std::move(declaration));
  }

  void scope(const std::string& path, bool enclosed) {
    while (m_position < m_tokens.size()) {
      const auto token = m_tokens[m_position];
      if (token.text == ";") {
        ++m_position;
      } else if (token.text == "}") {
        ++m_position;
        if (enclosed)
          return;
        error(path, token.start, token.end,
              "unmatched closing namespace brace");
      } else if (token.kind == Token::Kind::identifier &&
                 token.text == "namespace") {
        parse_namespace(path);
      } else {
        declaration(path);
      }
    }
    if (enclosed)
      error(path, m_source.size(), m_source.size(),
            "namespace is missing its closing brace");
  }

  void parse_namespace(const std::string& path) {
    const auto keyword = m_tokens[m_position++];
    if (m_position + 1 >= m_tokens.size() ||
        m_tokens[m_position].kind != Token::Kind::identifier ||
        m_tokens[m_position + 1].text != "{") {
      while (m_position < m_tokens.size() && m_tokens[m_position].text != ";" &&
             m_tokens[m_position].text != "}")
        ++m_position;
      const auto end =
          m_position < m_tokens.size() && m_tokens[m_position].text == ";"
              ? m_tokens[m_position++].end
              : keyword.end;
      error(path, keyword.start, end,
            "expected namespace name followed by '{'");
      return;
    }
    const auto nested =
        path.empty() ? std::string{m_tokens[m_position].text}
                     : path + "." + std::string{m_tokens[m_position].text};
    const auto namespace_index = m_result.namespaces.size();
    m_result.namespaces.push_back({nested, keyword.start, m_source.size()});
    m_position += 2;
    scope(nested, true);
    if (m_position > 0 && m_tokens[m_position - 1].text == "}") {
      m_result.namespaces[namespace_index].end = m_tokens[m_position - 1].end;
    }
  }

  void declaration(const std::string& path) {
    const auto first = m_position;
    auto terminator = first;
    while (terminator < m_tokens.size() && m_tokens[terminator].text != ";" &&
           m_tokens[terminator].text != "}") {
      if (terminator > first &&
          m_tokens[terminator].kind == Token::Kind::identifier &&
          terminator + 1 < m_tokens.size() &&
          (m_tokens[terminator + 1].text == ":" ||
           (m_tokens[terminator + 1].text == "=" &&
            m_tokens[terminator - 1].text != ":" &&
            (terminator + 2 >= m_tokens.size() ||
             m_tokens[terminator + 2].text != "=")) ||
           (m_tokens[terminator].text == "namespace" &&
            m_tokens[terminator + 1].kind == Token::Kind::identifier &&
            terminator + 2 < m_tokens.size() &&
            m_tokens[terminator + 2].text == "{")))
        break;
      ++terminator;
    }
    const bool semicolon =
        terminator < m_tokens.size() && m_tokens[terminator].text == ";";
    Document_Declaration node;
    node.namespace_path = path;
    node.start = m_tokens[first].start;
    node.end = semicolon                      ? m_tokens[terminator].end
               : terminator < m_tokens.size() ? m_tokens[terminator].start
                                              : m_source.size();
    m_position = semicolon ? terminator + 1 : terminator;
    auto index = first;
    if (m_tokens[index].kind == Token::Kind::identifier) {
      node.name = m_tokens[index++].text;
    } else {
      node.error = "expected a declaration name";
    }
    const bool annotated =
        node.error.empty() && index < terminator && m_tokens[index].text == ":";
    if (annotated) {
      ++index;
      if (index == terminator ||
          m_tokens[index].kind != Token::Kind::identifier) {
        node.error = "expected a declaration type";
      }
    }
    if (annotated && node.error.empty()) {
      node.type = m_tokens[index++].text;
      if (node.type == "Quantity") {
        node.quantity = true;
        if (index + 2 >= terminator || m_tokens[index].text != "(" ||
            m_tokens[index + 1].kind != Token::Kind::string ||
            !m_tokens[index + 1].terminated ||
            m_tokens[index + 1].text.size() < 2 ||
            m_tokens[index + 1].text.front() != '"' ||
            m_tokens[index + 1].text.back() != '"' ||
            m_tokens[index + 2].text != ")") {
          node.error = "expected Quantity(\"unit expression\")";
        } else {
          const auto text = m_tokens[index + 1].text;
          node.unit = std::string{text.substr(1, text.size() - 2)};
          node.type = "Quantity(\"" + node.unit + "\")";
          index += 3;
        }
      }
    }
    if (node.error.empty() &&
        (index == terminator || m_tokens[index++].text != "=")) {
      node.error = annotated ? "expected '=' after declaration type"
                             : "expected ':' or '=' after declaration name";
    }
    if (node.error.empty() && index == terminator) {
      node.error = "expected an initializer after '='";
    }
    if (node.error.empty()) {
      const auto expression_end =
          semicolon ? m_tokens[terminator].start : node.end;
      node.expression =
          document_detail::trim(document_detail::mask_comments(m_source.substr(
              m_tokens[index].start, expression_end - m_tokens[index].start)));
    }
    if (node.error.empty()) {
      try {
        ChaiScript_Parser<eval::Noop_Tracer, optimizer::No_Optimizer, 512, true,
                          true>
            parser;
        if (m_is_unit)
          parser.set_expression_units(m_is_unit);
        node.initializer =
            parser.parse(node.expression, "document initializer");
      } catch (const exception::eval_error& error) {
        node.expression_error = true;
        node.error = error.reason;
        if (const auto offset = document_detail::source_offset(
                node.expression, error.start_position)) {
          const auto tokens = document_detail::tokenize(node.expression);
          const auto token = std::find_if(tokens.begin(), tokens.end(),
                                          [offset](const Token& candidate) {
                                            return candidate.end > *offset;
                                          });
          const auto start = token == tokens.end() ? *offset : token->start;
          const auto end = token == tokens.end() ? *offset : token->end;
          node.error_range = {m_tokens[index].start + start,
                              m_tokens[index].start + end};
        }
      }
    }
    const auto missing_start = terminator < m_tokens.size()
                                   ? m_tokens[terminator].start
                                   : m_source.size();
    const auto missing_end = terminator < m_tokens.size()
                                 ? m_tokens[terminator].end
                                 : m_source.size();
    const bool separate_missing = !semicolon && !node.error.empty();
    if (!semicolon && !separate_missing) {
      node.error = "Expected ';' after declaration";
      node.error_range = {missing_start, missing_end};
    }
    m_result.declarations.push_back(std::move(node));
    if (separate_missing)
      error(path, missing_start, missing_end, "Expected ';' after declaration");
  }

  std::string m_source;
  std::vector<Token> m_tokens;
  std::function<bool(std::string_view)> m_is_unit;
  std::size_t m_position = 0;
  Document_AST m_result;
};

}  // namespace chaiscript::parser
