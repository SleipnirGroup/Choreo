// Copyright (c) Choreo contributors

#pragma once

#include <string>

#include <chaiscript/chaiscript.hpp>

namespace wpilib::expression::detail {

inline bool get_member_path(const chaiscript::AST_Node& node,
                            std::string& path) {
  using Type = chaiscript::AST_Node_Type;
  if (node.identifier == Type::Id) {
    path = node.text;
    return true;
  }
  const auto children = node.get_children();
  if (node.identifier != Type::Dot_Access || children.size() != 2 ||
      children[1].get().identifier != Type::Id ||
      !get_member_path(children[0].get(), path)) {
    return false;
  }
  path += "." + children[1].get().text;
  return true;
}

}  // namespace wpilib::expression::detail
