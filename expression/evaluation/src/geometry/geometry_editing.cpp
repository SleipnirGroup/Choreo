// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <choreo/expression/quantity_bindings.hpp>
#include <choreo/expression/syntax.hpp>

#include "../expression/expression_ast.hpp"
#include "choreo/expression/evaluation/expression.hpp"

namespace wpilib::expression {
namespace {

using detail::get_member_path;
using Ellipse = wpi::math::Ellipse2d;
using Pose = wpi::math::Pose2d;
using Rectangle = wpi::math::Rectangle2d;
using Rotation = wpi::math::Rotation2d;
using Transform = wpi::math::Transform2d;
using Translation = wpi::math::Translation2d;

bool is_literal_component(const chaiscript::AST_Node& node) {
  using Type = chaiscript::AST_Node_Type;
  switch (node.identifier) {
    case Type::Constant:
      return true;
    case Type::Id:
      return choreo::expression::unit_registry().contains(node.text);
    case Type::Prefix:
      if (node.text != "+" && node.text != "-") {
        return false;
      }
      break;
    case Type::Binary:
      if (node.text != "+" && node.text != "-" && node.text != "*" &&
          node.text != "/") {
        return false;
      }
      break;
    case Type::Parenthesized:
    case Type::Power:
    case Type::Implicit_Multiply:
      break;
    default:
      return false;
  }
  for (const auto& child : node.get_children()) {
    if (!is_literal_component(child.get())) {
      return false;
    }
  }
  return true;
}

std::string format_component(double value, std::string_view unit) {
  std::array<char, 64> buffer;
  const auto result =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  if (result.ec != std::errc{}) {
    throw std::runtime_error("could not format geometry component");
  }
  return std::string(buffer.data(), result.ptr) +
         (unit.empty() ? "" : " " + std::string(unit));
}

std::string format_degrees(double radians) {
  const double degrees = radians * (180.0 / std::numbers::pi);
  if (!std::isfinite(degrees)) {
    throw std::invalid_argument("geometry heading is too large to format");
  }
  if (std::abs(degrees) >= 1e15) {
    return format_component(degrees, "deg");
  }
  std::array<char, 64> buffer;
  const auto rounded = std::round(degrees * 1000.0) / 1000.0;
  const auto result =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                    rounded == 0 ? 0 : rounded, std::chars_format::fixed, 3);
  if (result.ec != std::errc{}) {
    throw std::runtime_error("could not format geometry heading");
  }
  std::string text(buffer.data(), result.ptr);
  while (text.back() == '0') {
    text.pop_back();
  }
  if (text.back() == '.') {
    text.pop_back();
  }
  return text + " deg";
}

struct GeometryNode {
  const chaiscript::AST_Node* node;
  // Zero denotes a whole literal component; otherwise this is the offset's
  // sign.
  int offset_sign;
  const chaiscript::AST_Node* right_offset_expression;
};

using GeometryNodes = std::map<std::string, GeometryNode>;

const chaiscript::AST_Node& unwrap_geometry_node(
    const chaiscript::AST_Node& node) {
  const auto children = node.get_children();
  if (node.identifier == chaiscript::AST_Node_Type::Parenthesized &&
      children.size() == 1) {
    return unwrap_geometry_node(children[0].get());
  }
  return node;
}

std::vector<std::reference_wrapper<chaiscript::AST_Node>> geometry_call(
    const chaiscript::AST_Node& node, std::string_view name) {
  using Type = chaiscript::AST_Node_Type;
  const auto& unwrapped = unwrap_geometry_node(node);
  const auto children = unwrapped.get_children();
  if (unwrapped.identifier != Type::Fun_Call || children.size() != 2 ||
      children[0].get().identifier != Type::Id ||
      children[0].get().text != name ||
      children[1].get().identifier != Type::Arg_List) {
    return {};
  }
  return children[1].get().get_children();
}

std::vector<std::reference_wrapper<chaiscript::AST_Node>>
inline_polygon_vertices(const choreo::expression::SyntaxTree& tree) {
  using Type = chaiscript::AST_Node_Type;
  const auto roots = tree.root().get_children();
  if (roots.size() != 1) {
    return {};
  }
  const auto& array = unwrap_geometry_node(roots[0].get());
  const auto children = array.get_children();
  if (array.identifier != Type::Inline_Array || children.size() != 1 ||
      children[0].get().identifier != Type::Arg_List) {
    return {};
  }
  return children[0].get().get_children();
}

struct RegularPolygonCall {
  std::vector<std::reference_wrapper<chaiscript::AST_Node>> arguments;
  GeometryRepresentation representation = GeometryRepresentation::standard;
  bool scalar_center = false;
};

RegularPolygonCall find_regular_polygon_call(const chaiscript::AST_Node& node) {
  auto arguments = geometry_call(node, "Inscribed");
  if (arguments.size() == 3) {
    return {std::move(arguments),
            GeometryRepresentation::regular_polygon_inscribed_circle, false};
  }
  if (arguments.size() == 5) {
    return {std::move(arguments),
            GeometryRepresentation::regular_polygon_inscribed_circle, true};
  }
  arguments = geometry_call(node, "Circumscribed");
  if (arguments.size() == 3) {
    return {std::move(arguments),
            GeometryRepresentation::regular_polygon_circumscribed_circle,
            false};
  }
  if (arguments.size() == 5) {
    return {std::move(arguments),
            GeometryRepresentation::regular_polygon_circumscribed_circle, true};
  }
  return {};
}

const units::precise_unit& geometry_component_unit(std::string_view id) {
  if (id == "vertexCount") {
    return units::precise::one;
  }
  return id.ends_with("heading") ? units::precise::rad : units::precise::m;
}

std::optional<std::size_t> source_separator(std::string_view source,
                                            std::size_t begin, std::size_t end,
                                            char token) {
  std::optional<std::size_t> separator;
  for (auto i = begin; i < end;) {
    if (std::isspace(static_cast<unsigned char>(source[i]))) {
      ++i;
    } else if (source[i] == token && !separator) {
      separator = i++;
    } else {
      return std::nullopt;
    }
  }
  return separator;
}

GeometryNodes find_geometry_nodes(
    const choreo::expression::SyntaxTree& tree, VariableType type,
    const EvaluationContext& context,
    const std::function<bool(std::string_view)>& has_variable) {
  GeometryNodes result;
  const auto roots = tree.root().get_children();
  if (roots.size() != 1) {
    return result;
  }
  auto add = [&](std::string id, const chaiscript::AST_Node& node) {
    if (is_literal_component(node)) {
      result.emplace(std::move(id), GeometryNode{&node, 0, nullptr});
      return;
    }
    const auto& expression = unwrap_geometry_node(node);
    const auto children = expression.get_children();
    if (expression.identifier != chaiscript::AST_Node_Type::Binary ||
        (expression.text != "+" && expression.text != "-") ||
        children.size() != 2) {
      return;
    }
    for (std::size_t offset_index = 0; offset_index < children.size();
         ++offset_index) {
      const auto& offset = children[offset_index].get();
      const auto& reference =
          unwrap_geometry_node(children[1 - offset_index].get());
      std::string path;
      if (!is_literal_component(offset) || !get_member_path(reference, path) ||
          !has_variable(path)) {
        continue;
      }
      const auto span = tree.span(offset);
      const auto offset_analysis =
          context.analyze(std::string_view{tree.print()}.substr(
              span.begin, span.end - span.begin));
      const auto& unit = geometry_component_unit(id);
      if (!offset_analysis.value || !offset_analysis.dimension ||
          offset_analysis.dimension->base_units() != unit.base_units()) {
        return;
      }
      const int sign = expression.text == "-" && offset_index == 1 ? -1 : 1;
      result.emplace(std::move(id),
                     GeometryNode{&offset, sign,
                                  offset_index == 1 ? &expression : nullptr});
      return;
    }
  };
  auto node_type = [&](const chaiscript::AST_Node& node) {
    const auto span = tree.span(node);
    return context.analyze(std::string_view{tree.print()}.substr(
        span.begin, span.end - span.begin));
  };
  auto translation = [&](const chaiscript::AST_Node& node,
                         const std::string& prefix) {
    const auto args = geometry_call(node, "Translation");
    if (args.size() != 2) {
      return;
    }
    // The second overload is polar; only a length-valued second argument is
    // Cartesian.
    const auto second = node_type(args[1].get());
    if (!second.dimension ||
        second.dimension->base_units() != units::precise::m.base_units()) {
      return;
    }
    add(prefix + "x", args[0].get());
    add(prefix + "y", args[1].get());
  };
  auto rotation = [&](const chaiscript::AST_Node& node, const std::string& id) {
    const auto args = geometry_call(node, "Rotation");
    if (args.size() == 1) {
      add(id, args[0].get());
    }
  };
  auto angle = [&](const chaiscript::AST_Node& node, const std::string& id) {
    if (!geometry_call(node, "Rotation").empty()) {
      rotation(node, id);
    } else {
      add(id, node);
    }
  };
  auto pose = [&](const chaiscript::AST_Node& node,
                  std::string_view constructor, const std::string& prefix) {
    const auto args = geometry_call(node, constructor);
    if (args.size() == 3) {
      add(prefix + "x", args[0].get());
      add(prefix + "y", args[1].get());
      angle(args[2].get(), prefix + "heading");
    } else if (args.size() == 2) {
      const auto first = node_type(args[0].get());
      if (first.type == VariableType::quantity) {
        add(prefix + "x", args[0].get());
        add(prefix + "y", args[1].get());
      } else if (first.type == VariableType::translation) {
        translation(args[0].get(), prefix);
        angle(args[1].get(), prefix + "heading");
      }
    } else if (args.size() == 1) {
      if (node_type(args[0].get()).type == VariableType::translation) {
        translation(args[0].get(), prefix);
      } else {
        angle(args[0].get(), prefix + "heading");
      }
    }
  };
  const auto* root = &roots[0].get();
  auto geometry_type = type;
  if (type == VariableType::polygon) {
    const auto args = geometry_call(*root, "Polygon");
    if (args.size() == 1) {
      root = &args[0].get();
      geometry_type = VariableType::rectangle;
    }
  }
  switch (geometry_type) {
    case VariableType::pose:
      pose(*root, "Pose", "");
      break;
    case VariableType::translation:
      translation(*root, "");
      break;
    case VariableType::rotation:
      rotation(*root, "heading");
      break;
    case VariableType::transform:
      pose(*root, "Transform", "");
      break;
    case VariableType::rectangle:
    case VariableType::ellipse: {
      const auto args = geometry_call(
          *root,
          geometry_type == VariableType::rectangle ? "Rectangle" : "Ellipse");
      const auto scalar_first =
          !args.empty() &&
          node_type(args[0].get()).type == VariableType::quantity;
      if (geometry_type == VariableType::ellipse && args.size() == 3 &&
          scalar_first) {
        add("center.x", args[0].get());
        add("center.y", args[1].get());
        add("radius", args[2].get());
      } else if (args.size() == 3) {
        pose(args[0].get(), "Pose", "center.");
        add("size.x", args[1].get());
        add("size.y", args[2].get());
      } else if (geometry_type == VariableType::rectangle && args.size() == 2 &&
                 scalar_first) {
        add("size.x", args[0].get());
        add("size.y", args[1].get());
      } else if (geometry_type == VariableType::rectangle && args.size() == 2) {
        pose(args[0].get(), "Pose", "corner.0.");
        translation(args[1].get(), "corner.1.");
      } else if (geometry_type == VariableType::ellipse && args.size() == 2) {
        translation(args[0].get(), "center.");
        add("radius", args[1].get());
      } else if (args.size() == 4) {
        add("center.x", args[0].get());
        add("center.y", args[1].get());
        add("size.x", args[2].get());
        add("size.y", args[3].get());
      } else if (args.size() == 5) {
        add("center.x", args[0].get());
        add("center.y", args[1].get());
        add("center.heading", args[2].get());
        add("size.x", args[3].get());
        add("size.y", args[4].get());
      }
      break;
    }
    case VariableType::polygon: {
      const auto regular = find_regular_polygon_call(*root);
      if (!regular.arguments.empty()) {
        if (regular.scalar_center) {
          add("center.x", regular.arguments[0].get());
          add("center.y", regular.arguments[1].get());
          add("center.heading", regular.arguments[2].get());
          add("radius", regular.arguments[3].get());
          add("vertexCount", regular.arguments[4].get());
        } else {
          pose(regular.arguments[0].get(), "Pose", "center.");
          add("radius", regular.arguments[1].get());
          add("vertexCount", regular.arguments[2].get());
        }
        break;
      }
      const auto vertices = inline_polygon_vertices(tree);
      for (std::size_t i = 0; i < vertices.size(); ++i) {
        translation(vertices[i].get(), "vertex." + std::to_string(i) + ".");
      }
      break;
    }
    case VariableType::quantity:
      break;
  }
  return result;
}

std::expected<void, std::string> check_polygon_editing(
    const EvaluationContext& context, std::string_view source,
    std::string_view action) {
  const auto analysis = context.analyze_geometry_handles(source);
  if (!analysis) {
    return std::unexpected(analysis.error());
  }
  if (analysis->type != VariableType::polygon || !analysis->can_insert_vertex) {
    return std::unexpected("vertex " + std::string(action) +
                           " requires an inline translation array");
  }
  return {};
}

std::expected<void, std::string> check_polygon_rewrite(
    const EvaluationContext& context, std::string_view source,
    bool require_insertion, std::string_view failure) {
  const auto updated = context.analyze_geometry_handles(source);
  if (!updated) {
    return std::unexpected(updated.error());
  }
  if (updated->type != VariableType::polygon ||
      (require_insertion && !updated->can_insert_vertex)) {
    return std::unexpected(std::string(failure));
  }
  return {};
}

}  // namespace

std::expected<GeometryHandles, std::string>
EvaluationContext::analyze_geometry_handles(std::string_view source) const {
  const auto analyzed = analyze(source);
  if (!analyzed.type || !analyzed.value ||
      *analyzed.type == VariableType::quantity) {
    return std::unexpected(analyzed.diagnostic ? analyzed.diagnostic->message
                                               : "expression is not geometry");
  }
  try {
    const auto tree = choreo::expression::SyntaxTree::parse(
        std::string(source), choreo::expression::quantity_parse_options());
    const auto nodes = find_geometry_nodes(
        tree, *analyzed.type, *this,
        [this](std::string_view path) { return has_geometry_variable(path); });
    GeometryHandles result{*analyzed.type, {}};
    auto add = [&](std::string id, double value) {
      if (!std::isfinite(value)) {
        throw std::invalid_argument("geometry component must be finite");
      }
      const bool editable = nodes.contains(id);
      result.components.push_back(
          {std::move(id), value, editable,
           editable ? "" : "component is computed or unsupported"});
    };
    auto add_pose = [&](const Pose& value, const std::string& prefix) {
      add(prefix + "x", value.X().value());
      add(prefix + "y", value.Y().value());
      add(prefix + "heading", value.Rotation().Radians().value());
    };
    auto add_rectangle = [&](const Rectangle& rectangle,
                             const chaiscript::AST_Node& root) {
      add_pose(rectangle.Center(), "center.");
      add("size.x", rectangle.XWidth().value());
      add("size.y", rectangle.YWidth().value());
      const auto args = geometry_call(root, "Rectangle");
      const auto source_of = [&](const chaiscript::AST_Node& node) {
        const auto span = tree.span(node);
        return std::string_view{tree.print()}.substr(span.begin,
                                                     span.end - span.begin);
      };
      if (args.size() == 2 &&
          analyze(source_of(args[0].get())).type == VariableType::pose) {
        result.representation = GeometryRepresentation::rectangle_corners;
        add_pose(evaluate_pose(source_of(args[0].get())), "corner.0.");
        const auto opposite = evaluate_translation(source_of(args[1].get()));
        add("corner.1.x", opposite.X().value());
        add("corner.1.y", opposite.Y().value());
      }
    };
    const auto& value = std::get<VariableValue>(*analyzed.value);
    switch (*analyzed.type) {
      case VariableType::pose:
        add_pose(std::get<Pose>(value), "");
        break;
      case VariableType::translation: {
        const auto& v = std::get<Translation>(value);
        add("x", v.X().value());
        add("y", v.Y().value());
        break;
      }
      case VariableType::rotation:
        add("heading", std::get<Rotation>(value).Radians().value());
        break;
      case VariableType::transform: {
        const auto& v = std::get<Transform>(value);
        add("x", v.X().value());
        add("y", v.Y().value());
        add("heading", v.Rotation().Radians().value());
        break;
      }
      case VariableType::rectangle: {
        const auto roots = tree.root().get_children();
        add_rectangle(std::get<Rectangle>(value), roots[0].get());
        break;
      }
      case VariableType::ellipse: {
        const auto& v = std::get<Ellipse>(value);
        if (v.XSemiAxis().value() <= 0 || v.YSemiAxis().value() <= 0) {
          return std::unexpected("ellipse semi-axes must be positive");
        }
        add_pose(v.Center(), "center.");
        const auto roots = tree.root().get_children();
        const auto args =
            roots.size() == 1
                ? geometry_call(roots[0].get(), "Ellipse")
                : std::vector<std::reference_wrapper<chaiscript::AST_Node>>{};
        bool scalar_circle = false;
        if (args.size() == 3) {
          const auto center_span = tree.span(args[0].get());
          const auto center = analyze(std::string_view{tree.print()}.substr(
              center_span.begin, center_span.end - center_span.begin));
          scalar_circle = center.type == VariableType::quantity;
        }
        if (args.size() == 2 || scalar_circle) {
          result.representation = GeometryRepresentation::circle;
          add("radius", v.XSemiAxis().value());
        } else {
          add("size.x", v.XSemiAxis().value());
          add("size.y", v.YSemiAxis().value());
        }
        break;
      }
      case VariableType::polygon: {
        const auto& v = std::get<wpi::math::Polygon2d>(value);
        const auto roots = tree.root().get_children();
        const auto rectangle_args =
            roots.size() == 1
                ? geometry_call(roots[0].get(), "Polygon")
                : std::vector<std::reference_wrapper<chaiscript::AST_Node>>{};
        if (rectangle_args.size() == 1) {
          const auto span = tree.span(rectangle_args[0].get());
          const auto rectangle =
              evaluate_rectangle(std::string_view{tree.print()}.substr(
                  span.begin, span.end - span.begin));
          result.representation = GeometryRepresentation::polygon_rectangle;
          add_rectangle(rectangle, rectangle_args[0].get());
          break;
        }
        const auto regular = roots.size() == 1
                                 ? find_regular_polygon_call(roots[0].get())
                                 : RegularPolygonCall{};
        if (!regular.arguments.empty()) {
          result.representation = regular.representation;
          std::string center_source;
          std::size_t radius_index = 1;
          if (regular.scalar_center) {
            const std::array center_spans{
                tree.span(regular.arguments[0].get()),
                tree.span(regular.arguments[1].get()),
                tree.span(regular.arguments[2].get())};
            center_source = "Pose(";
            for (std::size_t i = 0; i < center_spans.size(); ++i) {
              if (i > 0) {
                center_source += ", ";
              }
              center_source += std::string_view{tree.print()}.substr(
                  center_spans[i].begin,
                  center_spans[i].end - center_spans[i].begin);
            }
            center_source += ")";
            radius_index = 3;
          } else {
            const auto center_span = tree.span(regular.arguments[0].get());
            center_source = std::string(std::string_view{tree.print()}.substr(
                center_span.begin, center_span.end - center_span.begin));
          }
          add_pose(evaluate_pose(center_source), "center.");
          const auto radius_span =
              tree.span(regular.arguments[radius_index].get());
          const auto radius = evaluate(
              std::string_view{tree.print()}.substr(
                  radius_span.begin, radius_span.end - radius_span.begin),
              units::precise::m);
          const auto converted = in(radius, units::precise::m);
          if (!converted) {
            return std::unexpected(error_message(converted.error()));
          }
          add("radius", *converted);
          add("vertexCount", static_cast<double>(v.size()));
          break;
        }
        result.can_insert_vertex =
            v.size() >= 2 && inline_polygon_vertices(tree).size() == v.size();
        for (std::size_t i = 0; i < v.size(); ++i) {
          const auto prefix = "vertex." + std::to_string(i) + ".";
          add(prefix + "x", v.at(i).X().value());
          add(prefix + "y", v.at(i).Y().value());
        }
        break;
      }
      case VariableType::quantity:
        break;
    }
    return result;
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(error.reason);
  } catch (const std::invalid_argument& error) {
    return std::unexpected(error.what());
  }
}

std::expected<std::string, std::string>
EvaluationContext::insert_polygon_vertex(std::string_view source,
                                         std::size_t edge_index) const {
  if (const auto valid = check_polygon_editing(*this, source, "insertion");
      !valid) {
    return std::unexpected(valid.error());
  }
  try {
    const auto polygon = evaluate_polygon(source);
    if (edge_index >= polygon.size()) {
      return std::unexpected("polygon edge index is out of range");
    }
    const auto& first = polygon.at(edge_index);
    const auto& second = polygon.at((edge_index + 1) % polygon.size());
    const auto x = std::midpoint(first.X().value(), second.X().value());
    const auto y = std::midpoint(first.Y().value(), second.Y().value());
    const auto inserted = "Translation(" + format_component(x, "m") + ", " +
                          format_component(y, "m") + ")";
    const auto tree = choreo::expression::SyntaxTree::parse(
        std::string(source), choreo::expression::quantity_parse_options());
    const auto vertices = inline_polygon_vertices(tree);
    auto rewritten = tree.print();
    if (edge_index + 1 < vertices.size()) {
      rewritten.insert(tree.span(vertices[edge_index + 1].get()).begin,
                       inserted + ", ");
    } else {
      rewritten.insert(tree.span(vertices.back().get()).end, ", " + inserted);
    }
    if (const auto valid = check_polygon_rewrite(
            *this, rewritten, true,
            "polygon insertion produced invalid geometry");
        !valid) {
      return std::unexpected(valid.error());
    }
    return rewritten;
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(error.reason);
  } catch (const std::invalid_argument& error) {
    return std::unexpected(error.what());
  }
}

std::expected<std::string, std::string>
EvaluationContext::remove_polygon_vertex(std::string_view source,
                                         std::size_t vertex_index) const {
  if (const auto valid = check_polygon_editing(*this, source, "removal");
      !valid) {
    return std::unexpected(valid.error());
  }
  try {
    const auto tree = choreo::expression::SyntaxTree::parse(
        std::string(source), choreo::expression::quantity_parse_options());
    const auto vertices = inline_polygon_vertices(tree);
    if (vertices.size() <= 3) {
      return std::unexpected("a polygon must retain at least three vertices");
    }
    if (vertex_index >= vertices.size()) {
      return std::unexpected("polygon vertex index is out of range");
    }
    const auto target = tree.span(vertices[vertex_index].get());
    const bool last = vertex_index + 1 == vertices.size();
    const auto neighbor =
        tree.span(vertices[last ? vertex_index - 1 : vertex_index + 1].get());
    const auto separator =
        source_separator(tree.print(), last ? neighbor.end : target.end,
                         last ? target.begin : neighbor.begin, ',');
    if (!separator) {
      return std::unexpected("could not identify polygon vertex separator");
    }
    auto rewritten = tree.print();
    const auto begin = last ? *separator : target.begin;
    const auto end = last ? target.end : *separator + 1;
    rewritten.erase(begin, end - begin);
    if (const auto valid =
            check_polygon_rewrite(*this, rewritten, false,
                                  "polygon removal produced invalid geometry");
        !valid) {
      return std::unexpected(valid.error());
    }
    return rewritten;
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(error.reason);
  } catch (const std::invalid_argument& error) {
    return std::unexpected(error.what());
  }
}

std::expected<std::string, std::string>
EvaluationContext::edit_geometry_handles(
    std::string_view source,
    std::span<const GeometryComponentEdit> edits) const {
  const auto analysis = analyze_geometry_handles(source);
  if (!analysis) {
    return std::unexpected(analysis.error());
  }
  std::map<std::string_view, const GeometryComponent*> components;
  for (const auto& component : analysis->components) {
    components.emplace(component.id, &component);
  }
  std::set<std::string> ids;
  for (const auto& edit : edits) {
    const auto component = components.find(edit.id);
    if (!ids.insert(edit.id).second || component == components.end() ||
        !component->second->editable) {
      return std::unexpected(
          "geometry component is unknown, duplicate, or not editable: " +
          edit.id);
    }
    if (!std::isfinite(edit.value)) {
      return std::unexpected("geometry component must be finite");
    }
    if (edit.format_degrees && !edit.id.ends_with("heading")) {
      return std::unexpected("degree format requires a heading component");
    }
    if ((edit.id == "radius" || edit.id.starts_with("size.")) &&
        (edit.value < 0 ||
         ((analysis->type == VariableType::ellipse || edit.id == "radius") &&
          edit.value == 0))) {
      return std::unexpected("invalid geometry size");
    }
    if (edit.id == "vertexCount" && (edit.value < 3 || edit.value > 4096 ||
                                     std::floor(edit.value) != edit.value)) {
      return std::unexpected(
          "regular polygon vertex count must be an integer from 3 to 4096");
    }
  }
  try {
    const auto tree = choreo::expression::SyntaxTree::parse(
        std::string(source), choreo::expression::quantity_parse_options());
    const auto nodes = find_geometry_nodes(
        tree, analysis->type, *this,
        [this](std::string_view path) { return has_geometry_variable(path); });
    struct Replacement {
      std::size_t begin;
      std::size_t end;
      std::string text;
    };
    std::vector<Replacement> replacements;
    replacements.reserve(edits.size() * 2);
    for (const auto& edit : edits) {
      const auto node = nodes.find(edit.id);
      if (node == nodes.end()) {
        return std::unexpected("geometry component is no longer editable: " +
                               edit.id);
      }
      auto replacement = edit.value;
      const auto unit = geometry_component_unit(edit.id);
      if (node->second.offset_sign != 0) {
        const auto span = tree.span(*node->second.node);
        const auto offset = evaluate(std::string_view{tree.print()}.substr(
                                         span.begin, span.end - span.begin),
                                     unit);
        const auto converted = in(offset, unit);
        if (!converted) {
          return std::unexpected(error_message(converted.error()));
        }
        replacement =
            *converted +
            node->second.offset_sign *
                (edit.value - components.find(edit.id)->second->value);
        if (!std::isfinite(replacement)) {
          return std::unexpected("geometry offset must be finite");
        }
      }
      const auto& target = unwrap_geometry_node(*node->second.node);
      const auto span = tree.span(target);
      if (std::signbit(replacement) && node->second.right_offset_expression) {
        const auto& expression = *node->second.right_offset_expression;
        const auto children = expression.get_children();
        const auto left = tree.span(children[0].get());
        const auto right = tree.span(children[1].get());
        const auto op = source_separator(tree.print(), left.end, right.begin,
                                         expression.text[0]);
        if (!op) {
          return std::unexpected("could not identify geometry offset operator");
        }
        replacements.push_back(
            {*op, *op + 1, expression.text == "+" ? "-" : "+"});
        replacement = -replacement;
      }
      auto text = edit.format_degrees
                      ? format_degrees(replacement)
                      : format_component(replacement,
                                         edit.id == "vertexCount"       ? ""
                                         : edit.id.ends_with("heading") ? "rad"
                                                                        : "m");
      if (text.starts_with('-') && span.begin > 0 &&
          (tree.print()[span.begin - 1] == '+' ||
           tree.print()[span.begin - 1] == '-')) {
        text.insert(0, " ");
      }
      replacements.push_back({span.begin, span.end, std::move(text)});
    }
    // All spans refer to the original tree; assemble them without shifting
    // later spans.
    std::sort(replacements.begin(), replacements.end(),
              [](const auto& a, const auto& b) { return a.begin < b.begin; });
    std::string rewritten;
    rewritten.reserve(tree.print().size());
    std::size_t cursor = 0;
    for (const auto& replacement : replacements) {
      if (replacement.begin < cursor || replacement.end < replacement.begin ||
          replacement.end > tree.print().size()) {
        return std::unexpected("overlapping or invalid geometry edit spans");
      }
      rewritten.append(tree.print(), cursor, replacement.begin - cursor);
      rewritten.append(replacement.text);
      cursor = replacement.end;
    }
    rewritten.append(tree.print(), cursor, std::string::npos);
    const auto updated = analyze_geometry_handles(rewritten);
    if (!updated || updated->type != analysis->type) {
      return std::unexpected(updated ? "geometry type changed"
                                     : updated.error());
    }
    return rewritten;
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(error.reason);
  } catch (const std::invalid_argument& error) {
    return std::unexpected(error.what());
  }
}

}  // namespace wpilib::expression
