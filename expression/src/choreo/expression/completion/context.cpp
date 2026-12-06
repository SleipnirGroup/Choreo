// Copyright (c) Choreo contributors

#include "context.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace choreo::expression::completion::detail {

bool Identifier(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) ||
         character == '_';
}

// Find the numeric prefix of an adjacent unit literal, such as "2.5e-3m".
std::size_t NumericEnd(std::string_view source, std::size_t start) {
  auto end = start;
  const auto digit = [&](std::size_t position) {
    return position < source.size() &&
           std::isdigit(static_cast<unsigned char>(source[position]));
  };
  while (digit(end)) {
    ++end;
  }
  // A decimal point belongs to the number only when followed by a digit.
  if (end < source.size() && source[end] == '.' && digit(end + 1)) {
    ++end;
    while (digit(end)) {
      ++end;
    }
  }
  // Keep an incomplete exponent, such as "2e-", outside the numeric prefix.
  if (end < source.size() && (source[end] == 'e' || source[end] == 'E')) {
    auto exponent = end + 1;
    if (exponent < source.size() &&
        (source[exponent] == '+' || source[exponent] == '-')) {
      ++exponent;
    }
    const auto digits = exponent;
    while (digit(exponent)) {
      ++exponent;
    }
    if (exponent != digits) {
      end = exponent;
    }
  }
  return end;
}

Token FindToken(std::string_view source, std::size_t cursor) {
  auto start = cursor;
  auto end = cursor;
  while (start > 0 && Identifier(source[start - 1])) {
    --start;
  }
  while (end < source.size() && Identifier(source[end])) {
    ++end;
  }
  if (start < cursor &&
      std::isdigit(static_cast<unsigned char>(source[start]))) {
    const auto numericEnd = NumericEnd(source, start);
    if (numericEnd <= cursor && numericEnd < end) {
      start = numericEnd;
    }
  }
  return {start, end, std::string{source.substr(start, cursor - start)}};
}

bool MemberPath(const Node& node, std::string& path) {
  if (node.identifier == Kind::Id) {
    path = node.text;
    return true;
  }
  const auto children = node.get_children();
  if (node.identifier == Kind::Dot_Access && children.size() == 2 &&
      children[1].get().identifier == Kind::Id &&
      MemberPath(children[0].get(), path)) {
    path += "." + children[1].get().text;
    return true;
  }
  return false;
}

std::optional<Call> ReadCall(const Node& node) {
  const auto children = node.get_children();
  // In "pose.RotateBy(x)", the dot node supplies the receiver and its right
  // child supplies the call; a bare "pose.X" has no explicit arguments.
  if (node.identifier == Kind::Dot_Access && children.size() == 2) {
    if (auto call = ReadCall(children[1].get())) {
      call->receiver = &children[0].get();
      return call;
    }
    if (children[1].get().identifier == Kind::Id) {
      return Call{children[1].get().text, &children[0].get(), {}};
    }
  }
  // Free calls contain an identifier followed by an argument-list node.
  if ((node.identifier == Kind::Fun_Call ||
       node.identifier == Kind::Unused_Return_Fun_Call) &&
      children.size() == 2 && children[0].get().identifier == Kind::Id &&
      children[1].get().identifier == Kind::Arg_List) {
    Call call{children[0].get().text};
    for (const auto& argument : children[1].get().get_children()) {
      call.arguments.push_back(&argument.get());
    }
    return call;
  }
  return std::nullopt;
}

bool ContainsCursor(const Node& node, std::string_view cursor) {
  if (node.identifier == Kind::Id && node.text == cursor) {
    return true;
  }
  for (const auto& child : node.get_children()) {
    if (ContainsCursor(child.get(), cursor)) {
      return true;
    }
  }
  return false;
}

// Append the marker's root-to-leaf path, or leave the path unchanged if absent.
bool CursorPath(const Node& node, std::vector<const Node*>& path,
                std::string_view cursor) {
  path.push_back(&node);
  if (node.identifier == Kind::Id && node.text == cursor) {
    return true;
  }
  for (const auto& child : node.get_children()) {
    if (CursorPath(child.get(), path, cursor)) {
      return true;
    }
  }
  path.pop_back();
  return false;
}

// Signed or parenthesized numeric literals also indicate a unit context.
bool NumericLiteral(const Node& node) {
  if (node.identifier == Kind::Constant) {
    return !node.text.empty() &&
           (std::isdigit(static_cast<unsigned char>(node.text.front())) ||
            node.text.front() == '.');
  }
  const auto children = node.get_children();
  return children.size() == 1 &&
         (node.identifier == Kind::Parenthesized ||
          (node.identifier == Kind::Prefix &&
           (node.text == "+" || node.text == "-"))) &&
         NumericLiteral(children.front().get());
}

Balance BalanceSource(std::string_view source) {
  std::string stack;
  char quote = 0;
  bool escaped = false;
  for (const auto character : source) {
    // Delimiters inside a quoted string, including escaped quotes, do not
    // affect the stack of missing closing parentheses and brackets.
    if (quote) {
      if (escaped) {
        escaped = false;
      } else if (character == '\\') {
        escaped = true;
      } else if (character == quote) {
        quote = 0;
      }
    } else if (character == '"' || character == '\'') {
      quote = character;
    } else if (character == '(' || character == '[') {
      stack += character == '(' ? ')' : ']';
    } else if ((character == ')' || character == ']') && !stack.empty() &&
               stack.back() == character) {
      stack.pop_back();
    }
  }
  // The innermost unfinished delimiter must be closed first.
  std::reverse(stack.begin(), stack.end());
  return {stack, quote != 0};
}

ParseOptions ParserOptions(const Catalog& catalog) {
  ParseOptions options{[&catalog](std::string_view name) {
                         return catalog.units.contains(std::string(name));
                       },
                       {}};
  for (const auto& function : catalog.functions) {
    if (catalog.units.contains(function.name)) {
      options.functionAliases.emplace(function.name, function.name);
    }
  }
  return options;
}

std::string CursorIdentifier(std::string_view source) {
  std::string cursor{"__choreo_completion_cursor"};
  while (source.find(cursor) != std::string_view::npos) {
    cursor += '_';
  }
  return cursor;
}

std::optional<SyntaxTree> Recover(std::string& source, const Request& request,
                                  const Token& token, std::string_view cursor,
                                  const Catalog& catalog,
                                  std::optional<std::string>& diagnostic) {
  // Keep the suffix when possible so nested context remains available.
  source = request.expression.substr(0, token.start) + std::string{cursor} +
           request.expression.substr(token.end);
  try {
    return SyntaxTree::Parse(source, ParserOptions(catalog));
  } catch (const chaiscript::exception::eval_error&) {
    // Retry with the prefix and synthesized closers for incomplete drafts.
    source = request.expression.substr(0, token.start) + std::string{cursor};
    source += BalanceSource(source).closers;
    try {
      return SyntaxTree::Parse(source, ParserOptions(catalog));
    } catch (const chaiscript::exception::eval_error& error) {
      diagnostic = DescribeParseError(source, error).message;
      return std::nullopt;
    }
  }
}

std::optional<CursorContext> FindCursorContext(const SyntaxTree& tree,
                                               std::string_view cursor) {
  std::vector<const Node*> path;
  if (!CursorPath(tree.Root(), path, cursor)) {
    return std::nullopt;
  }
  CursorContext context;
  // Walk outward from the marker to find a member and the innermost call.
  for (auto position = path.rbegin(); position != path.rend(); ++position) {
    const auto children = (*position)->get_children();
    if ((*position)->identifier == Kind::Dot_Access && children.size() == 2) {
      const auto target = ReadCall(children[1].get());
      if ((children[1].get().identifier == Kind::Id &&
           children[1].get().text == cursor) ||
          (target && target->name == cursor)) {
        context.member = *position;
      }
    }
    // A dot-call child and its parent represent one call with a receiver.
    const auto parent = std::next(position);
    if (parent != path.rend() && (*parent)->identifier == Kind::Dot_Access) {
      const auto siblings = (*parent)->get_children();
      if (siblings.size() == 2 && &siblings[1].get() == *position) {
        continue;
      }
    }
    if (auto candidate = ReadCall(**position);
        candidate && candidate->name != cursor) {
      for (std::size_t index = 0; index < candidate->arguments.size();
           ++index) {
        if (ContainsCursor(*candidate->arguments[index], cursor)) {
          context.call = std::move(candidate);
          context.argumentIndex = index;
          break;
        }
      }
      if (context.call) {
        break;
      }
    }
  }
  // A marker immediately after a numeric literal denotes a unit context.
  if (path.size() > 1) {
    const auto* parent = path[path.size() - 2];
    if (parent->identifier == Kind::Implicit_Multiply) {
      const auto children = parent->get_children();
      context.unitContext = children.size() == 2 &&
                            NumericLiteral(children[0].get()) &&
                            children[1].get().text == cursor;
    }
  }
  return context;
}

}  // namespace choreo::expression::completion::detail
