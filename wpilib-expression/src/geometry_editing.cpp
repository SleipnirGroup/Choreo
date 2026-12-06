// Copyright (c) Choreo contributors

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <choreo/expression/quantity_bindings.hpp>
#include <choreo/expression/syntax.hpp>

#include "expression_ast.hpp"
#include "wpilib-expression/expression.hpp"

namespace wpilib::expression {
namespace {

using detail::GetMemberPath;
using Ellipse = wpi::math::Ellipse2d;
using Pose = wpi::math::Pose2d;
using Rectangle = wpi::math::Rectangle2d;
using Rotation = wpi::math::Rotation2d;
using Transform = wpi::math::Transform2d;
using Translation = wpi::math::Translation2d;
using Twist = wpi::math::Twist2d;

bool IsLiteralComponent(const chaiscript::AST_Node& node) {
  using Type = chaiscript::AST_Node_Type;
  switch (node.identifier) {
    case Type::Constant:
      return true;
    case Type::Id:
      return choreo::expression::UnitRegistry().contains(node.text);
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
    case Type::Numeric_Fraction:
      break;
    default:
      return false;
  }
  for (const auto& child : node.get_children()) {
    if (!IsLiteralComponent(child.get())) {
      return false;
    }
  }
  return true;
}

std::vector<std::reference_wrapper<chaiscript::AST_Node>> PoseArguments(
    const choreo::expression::SyntaxTree& tree) {
  using Type = chaiscript::AST_Node_Type;
  const auto roots = tree.Root().get_children();
  if (roots.size() != 1 || roots[0].get().identifier != Type::Fun_Call) {
    return {};
  }
  const auto call = roots[0].get().get_children();
  if (call.size() != 2 || call[0].get().identifier != Type::Id ||
      call[0].get().text != "Pose" ||
      call[1].get().identifier != Type::Arg_List) {
    return {};
  }
  auto arguments = call[1].get().get_children();
  if (arguments.size() != 3) {
    return {};
  }
  return arguments;
}

std::string FormatComponent(double value, std::string_view unit) {
  std::array<char, 64> buffer;
  const auto result =
      std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  if (result.ec != std::errc{}) {
    throw std::runtime_error("could not format waypoint component");
  }
  return std::string(buffer.data(), result.ptr) +
         (unit.empty() ? "" : " " + std::string(unit));
}

struct GeometryNode {
  const chaiscript::AST_Node* node;
  // Zero denotes a whole literal component; otherwise this is the offset's
  // sign.
  int offsetSign;
  const chaiscript::AST_Node* rightOffsetExpression;
};

using GeometryNodes = std::map<std::string, GeometryNode>;

const chaiscript::AST_Node& UnwrapGeometryNode(
    const chaiscript::AST_Node& node) {
  const auto children = node.get_children();
  if (node.identifier == chaiscript::AST_Node_Type::Parenthesized &&
      children.size() == 1) {
    return UnwrapGeometryNode(children[0].get());
  }
  return node;
}

std::vector<std::reference_wrapper<chaiscript::AST_Node>> GeometryCall(
    const chaiscript::AST_Node& node, std::string_view name) {
  using Type = chaiscript::AST_Node_Type;
  const auto& unwrapped = UnwrapGeometryNode(node);
  const auto children = unwrapped.get_children();
  if (unwrapped.identifier != Type::Fun_Call || children.size() != 2 ||
      children[0].get().identifier != Type::Id ||
      children[0].get().text != name ||
      children[1].get().identifier != Type::Arg_List) {
    return {};
  }
  return children[1].get().get_children();
}

std::vector<std::reference_wrapper<chaiscript::AST_Node>> InlinePolygonVertices(
    const choreo::expression::SyntaxTree& tree) {
  using Type = chaiscript::AST_Node_Type;
  const auto roots = tree.Root().get_children();
  if (roots.size() != 1) {
    return {};
  }
  const auto& array = UnwrapGeometryNode(roots[0].get());
  const auto children = array.get_children();
  if (array.identifier != Type::Inline_Array || children.size() != 1 ||
      children[0].get().identifier != Type::Arg_List) {
    return {};
  }
  return children[0].get().get_children();
}

struct RegularPolygonCall {
  std::vector<std::reference_wrapper<chaiscript::AST_Node>> arguments;
  GeometryRepresentation representation = GeometryRepresentation::Standard;
  bool scalarCenter = false;
};

RegularPolygonCall FindRegularPolygonCall(const chaiscript::AST_Node& node) {
  auto arguments = GeometryCall(node, "Inscribed");
  if (arguments.size() == 3) {
    return {std::move(arguments),
            GeometryRepresentation::RegularPolygonInscribedCircle, false};
  }
  if (arguments.size() == 5) {
    return {std::move(arguments),
            GeometryRepresentation::RegularPolygonInscribedCircle, true};
  }
  arguments = GeometryCall(node, "Circumscribed");
  if (arguments.size() == 3) {
    return {std::move(arguments),
            GeometryRepresentation::RegularPolygonCircumscribedCircle, false};
  }
  if (arguments.size() == 5) {
    return {std::move(arguments),
            GeometryRepresentation::RegularPolygonCircumscribedCircle, true};
  }
  return {};
}

const units::precise_unit& GeometryComponentUnit(std::string_view id) {
  if (id == "vertexCount") {
    return units::precise::one;
  }
  return id.ends_with("heading") ? units::precise::rad : units::precise::m;
}

std::optional<std::size_t> SourceSeparator(std::string_view source,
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

GeometryNodes FindGeometryNodes(
    const choreo::expression::SyntaxTree& tree, VariableType type,
    const EvaluationContext& context,
    const std::function<bool(std::string_view)>& hasVariable) {
  GeometryNodes result;
  const auto roots = tree.Root().get_children();
  if (roots.size() != 1) {
    return result;
  }
  auto add = [&](std::string id, const chaiscript::AST_Node& node) {
    if (IsLiteralComponent(node)) {
      result.emplace(std::move(id), GeometryNode{&node, 0, nullptr});
      return;
    }
    const auto& expression = UnwrapGeometryNode(node);
    const auto children = expression.get_children();
    if (expression.identifier != chaiscript::AST_Node_Type::Binary ||
        (expression.text != "+" && expression.text != "-") ||
        children.size() != 2) {
      return;
    }
    for (std::size_t offsetIndex = 0; offsetIndex < children.size();
         ++offsetIndex) {
      const auto& offset = children[offsetIndex].get();
      const auto& reference =
          UnwrapGeometryNode(children[1 - offsetIndex].get());
      std::string path;
      if (!IsLiteralComponent(offset) || !GetMemberPath(reference, path) ||
          !hasVariable(path)) {
        continue;
      }
      const auto span = tree.Span(offset);
      const auto offsetAnalysis =
          context.Analyze(std::string_view{tree.Print()}.substr(
              span.begin, span.end - span.begin));
      const auto& unit = GeometryComponentUnit(id);
      if (!offsetAnalysis.value || !offsetAnalysis.dimension ||
          offsetAnalysis.dimension->base_units() != unit.base_units()) {
        return;
      }
      const int sign = expression.text == "-" && offsetIndex == 1 ? -1 : 1;
      result.emplace(std::move(id),
                     GeometryNode{&offset, sign,
                                  offsetIndex == 1 ? &expression : nullptr});
      return;
    }
  };
  auto nodeType = [&](const chaiscript::AST_Node& node) {
    const auto span = tree.Span(node);
    return context.Analyze(std::string_view{tree.Print()}.substr(
        span.begin, span.end - span.begin));
  };
  auto translation = [&](const chaiscript::AST_Node& node,
                         const std::string& prefix) {
    const auto args = GeometryCall(node, "Translation");
    if (args.size() != 2) {
      return;
    }
    // The second overload is polar; only a length-valued second argument is
    // Cartesian.
    const auto second = nodeType(args[1].get());
    if (!second.dimension ||
        second.dimension->base_units() != units::precise::m.base_units()) {
      return;
    }
    add(prefix + "x", args[0].get());
    add(prefix + "y", args[1].get());
  };
  auto rotation = [&](const chaiscript::AST_Node& node, const std::string& id) {
    const auto args = GeometryCall(node, "Rotation");
    if (args.size() == 1) {
      add(id, args[0].get());
    }
  };
  auto angle = [&](const chaiscript::AST_Node& node, const std::string& id) {
    if (!GeometryCall(node, "Rotation").empty()) {
      rotation(node, id);
    } else {
      add(id, node);
    }
  };
  auto pose = [&](const chaiscript::AST_Node& node,
                  std::string_view constructor, const std::string& prefix) {
    const auto args = GeometryCall(node, constructor);
    if (args.size() == 3) {
      add(prefix + "x", args[0].get());
      add(prefix + "y", args[1].get());
      angle(args[2].get(), prefix + "heading");
    } else if (args.size() == 2) {
      const auto first = nodeType(args[0].get());
      if (first.type == VariableType::Quantity) {
        add(prefix + "x", args[0].get());
        add(prefix + "y", args[1].get());
      } else if (first.type == VariableType::Translation) {
        translation(args[0].get(), prefix);
        angle(args[1].get(), prefix + "heading");
      }
    } else if (args.size() == 1) {
      if (nodeType(args[0].get()).type == VariableType::Translation) {
        translation(args[0].get(), prefix);
      } else {
        angle(args[0].get(), prefix + "heading");
      }
    }
  };
  const auto& root = roots[0].get();
  switch (type) {
    case VariableType::Pose:
      pose(root, "Pose", "");
      break;
    case VariableType::Translation:
      translation(root, "");
      break;
    case VariableType::Rotation:
      rotation(root, "heading");
      break;
    case VariableType::Transform:
      pose(root, "Transform", "");
      break;
    case VariableType::Twist: {
      const auto args = GeometryCall(root, "Twist");
      if (args.size() == 3) {
        add("x", args[0].get());
        add("y", args[1].get());
        add("heading", args[2].get());
      }
      break;
    }
    case VariableType::Rectangle:
    case VariableType::Ellipse: {
      const auto args = GeometryCall(
          root, type == VariableType::Rectangle ? "Rectangle" : "Ellipse");
      const auto scalarFirst = !args.empty() && nodeType(args[0].get()).type ==
                                                    VariableType::Quantity;
      if (type == VariableType::Ellipse && args.size() == 3 && scalarFirst) {
        add("center.x", args[0].get());
        add("center.y", args[1].get());
        add("radius", args[2].get());
      } else if (args.size() == 3) {
        pose(args[0].get(), "Pose", "center.");
        add("size.x", args[1].get());
        add("size.y", args[2].get());
      } else if (type == VariableType::Rectangle && args.size() == 2) {
        translation(args[0].get(), "corner.0.");
        translation(args[1].get(), "corner.1.");
      } else if (type == VariableType::Ellipse && args.size() == 2) {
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
    case VariableType::Polygon: {
      const auto regular = FindRegularPolygonCall(root);
      if (!regular.arguments.empty()) {
        if (regular.scalarCenter) {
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
      const auto vertices = InlinePolygonVertices(tree);
      for (std::size_t i = 0; i < vertices.size(); ++i) {
        translation(vertices[i].get(), "vertex." + std::to_string(i) + ".");
      }
      break;
    }
    case VariableType::Quantity:
      break;
  }
  return result;
}

std::expected<void, std::string> CheckPolygonEditing(
    const EvaluationContext& context, std::string_view source,
    std::string_view action) {
  const auto analysis = context.AnalyzeGeometryHandles(source);
  if (!analysis) {
    return std::unexpected(analysis.error());
  }
  if (analysis->type != VariableType::Polygon || !analysis->canInsertVertex) {
    return std::unexpected("vertex " + std::string(action) +
                           " requires an inline translation array");
  }
  return {};
}

std::expected<void, std::string> CheckPolygonRewrite(
    const EvaluationContext& context, std::string_view source,
    bool requireInsertion, std::string_view failure) {
  const auto updated = context.AnalyzeGeometryHandles(source);
  if (!updated) {
    return std::unexpected(updated.error());
  }
  if (updated->type != VariableType::Polygon ||
      (requireInsertion && !updated->canInsertVertex)) {
    return std::unexpected(std::string(failure));
  }
  return {};
}

}  // namespace

std::expected<WaypointPoseEditability, WaypointPoseEditError>
EvaluationContext::AnalyzeWaypointPose(std::string_view source) const {
  using Code = WaypointPoseEditError::Code;
  try {
    auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    const auto arguments = PoseArguments(tree);
    if (arguments.empty()) {
      return std::unexpected(WaypointPoseEditError{
          Code::NotLiteral,
          "waypoint pose must be a three-component Pose constructor"});
    }
    const auto pose = EvaluatePose(source);
    if (!std::isfinite(pose.X().value()) || !std::isfinite(pose.Y().value()) ||
        !std::isfinite(pose.Rotation().Radians().value())) {
      return std::unexpected(WaypointPoseEditError{
          Code::NonFinite, "waypoint pose must be finite"});
    }
    return WaypointPoseEditability{IsLiteralComponent(arguments[0].get()),
                                   IsLiteralComponent(arguments[1].get()),
                                   IsLiteralComponent(arguments[2].get())};
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.reason});
  } catch (const chaiscript::exception::bad_boxed_cast& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.what()});
  } catch (const std::invalid_argument& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.what()});
  }
}

std::expected<std::string, WaypointPoseEditError>
EvaluationContext::EditWaypointPose(std::string_view source,
                                    const WaypointPoseEdit& edit) const {
  using Code = WaypointPoseEditError::Code;
  const std::array values{edit.x, edit.y, edit.heading};
  for (const auto& value : values) {
    if (value && !std::isfinite(*value)) {
      return std::unexpected(WaypointPoseEditError{
          Code::NonFinite, "waypoint value must be finite"});
    }
  }
  const auto editable = AnalyzeWaypointPose(source);
  if (!editable) {
    return std::unexpected(editable.error());
  }
  const std::array allowed{editable->x, editable->y, editable->heading};
  if ((!allowed[0] && !allowed[1] && !allowed[2]) || (edit.x && !allowed[0]) ||
      (edit.y && !allowed[1]) || (edit.heading && !allowed[2])) {
    return std::unexpected(WaypointPoseEditError{
        Code::NotLiteral,
        "requested waypoint component is not a literal unit expression"});
  }
  try {
    auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    constexpr std::array<std::string_view, 3> units{"m", "m", "rad"};
    for (std::size_t index = 0; index < values.size(); ++index) {
      if (values[index]) {
        const auto arguments = PoseArguments(tree);
        tree = tree.Replace(arguments[index].get(),
                            FormatComponent(*values[index], units[index]));
      }
    }
    const auto pose = EvaluatePose(tree.Print());
    if (!std::isfinite(pose.X().value()) || !std::isfinite(pose.Y().value()) ||
        !std::isfinite(pose.Rotation().Radians().value())) {
      return std::unexpected(WaypointPoseEditError{
          Code::NonFinite, "waypoint pose must be finite"});
    }
    return tree.Print();
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.reason});
  } catch (const chaiscript::exception::bad_boxed_cast& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.what()});
  } catch (const std::invalid_argument& error) {
    return std::unexpected(
        WaypointPoseEditError{Code::InvalidExpression, error.what()});
  }
}

std::expected<GeometryHandles, std::string>
EvaluationContext::AnalyzeGeometryHandles(std::string_view source) const {
  const auto analyzed = Analyze(source);
  if (!analyzed.type || !analyzed.value ||
      *analyzed.type == VariableType::Quantity) {
    return std::unexpected(analyzed.diagnostic ? analyzed.diagnostic->message
                                               : "expression is not geometry");
  }
  try {
    const auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    const auto nodes = FindGeometryNodes(
        tree, *analyzed.type, *this,
        [this](std::string_view path) { return HasGeometryVariable(path); });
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
    auto addPose = [&](const Pose& value, const std::string& prefix) {
      add(prefix + "x", value.X().value());
      add(prefix + "y", value.Y().value());
      add(prefix + "heading", value.Rotation().Radians().value());
    };
    const auto& value = std::get<VariableValue>(*analyzed.value);
    switch (*analyzed.type) {
      case VariableType::Pose:
        addPose(std::get<Pose>(value), "");
        break;
      case VariableType::Translation: {
        const auto& v = std::get<Translation>(value);
        add("x", v.X().value());
        add("y", v.Y().value());
        break;
      }
      case VariableType::Rotation:
        add("heading", std::get<Rotation>(value).Radians().value());
        break;
      case VariableType::Transform: {
        const auto& v = std::get<Transform>(value);
        add("x", v.X().value());
        add("y", v.Y().value());
        add("heading", v.Rotation().Radians().value());
        break;
      }
      case VariableType::Twist: {
        const auto& v = std::get<Twist>(value);
        add("x", v.dx.value());
        add("y", v.dy.value());
        add("heading", v.dtheta.value());
        break;
      }
      case VariableType::Rectangle: {
        const auto& v = std::get<Rectangle>(value);
        addPose(v.Center(), "center.");
        add("size.x", v.XWidth().value());
        add("size.y", v.YWidth().value());
        const auto roots = tree.Root().get_children();
        const auto args =
            roots.size() == 1
                ? GeometryCall(roots[0].get(), "Rectangle")
                : std::vector<std::reference_wrapper<chaiscript::AST_Node>>{};
        if (args.size() == 2) {
          result.representation = GeometryRepresentation::RectangleCorners;
          for (std::size_t i = 0; i < args.size(); ++i) {
            const auto span = tree.Span(args[i].get());
            const auto corner =
                EvaluateTranslation(std::string_view{tree.Print()}.substr(
                    span.begin, span.end - span.begin));
            const auto prefix = "corner." + std::to_string(i) + ".";
            add(prefix + "x", corner.X().value());
            add(prefix + "y", corner.Y().value());
          }
        }
        break;
      }
      case VariableType::Ellipse: {
        const auto& v = std::get<Ellipse>(value);
        if (v.XSemiAxis().value() <= 0 || v.YSemiAxis().value() <= 0) {
          return std::unexpected("ellipse semi-axes must be positive");
        }
        addPose(v.Center(), "center.");
        const auto roots = tree.Root().get_children();
        const auto args =
            roots.size() == 1
                ? GeometryCall(roots[0].get(), "Ellipse")
                : std::vector<std::reference_wrapper<chaiscript::AST_Node>>{};
        bool scalarCircle = false;
        if (args.size() == 3) {
          const auto centerSpan = tree.Span(args[0].get());
          const auto center = Analyze(std::string_view{tree.Print()}.substr(
              centerSpan.begin, centerSpan.end - centerSpan.begin));
          scalarCircle = center.type == VariableType::Quantity;
        }
        if (args.size() == 2 || scalarCircle) {
          result.representation = GeometryRepresentation::Circle;
          add("radius", v.XSemiAxis().value());
        } else {
          add("size.x", v.XSemiAxis().value());
          add("size.y", v.YSemiAxis().value());
        }
        break;
      }
      case VariableType::Polygon: {
        const auto& v = std::get<wpi::math::Polygon2d>(value);
        const auto roots = tree.Root().get_children();
        const auto regular = roots.size() == 1
                                 ? FindRegularPolygonCall(roots[0].get())
                                 : RegularPolygonCall{};
        if (!regular.arguments.empty()) {
          result.representation = regular.representation;
          std::string centerSource;
          std::size_t radiusIndex = 1;
          if (regular.scalarCenter) {
            const std::array centerSpans{tree.Span(regular.arguments[0].get()),
                                         tree.Span(regular.arguments[1].get()),
                                         tree.Span(regular.arguments[2].get())};
            centerSource = "Pose(";
            for (std::size_t i = 0; i < centerSpans.size(); ++i) {
              if (i > 0) {
                centerSource += ", ";
              }
              centerSource += std::string_view{tree.Print()}.substr(
                  centerSpans[i].begin,
                  centerSpans[i].end - centerSpans[i].begin);
            }
            centerSource += ")";
            radiusIndex = 3;
          } else {
            const auto centerSpan = tree.Span(regular.arguments[0].get());
            centerSource = std::string(std::string_view{tree.Print()}.substr(
                centerSpan.begin, centerSpan.end - centerSpan.begin));
          }
          addPose(EvaluatePose(centerSource), "center.");
          const auto radiusSpan =
              tree.Span(regular.arguments[radiusIndex].get());
          const auto radius =
              Evaluate(std::string_view{tree.Print()}.substr(
                           radiusSpan.begin, radiusSpan.end - radiusSpan.begin),
                       units::precise::m);
          const auto converted = In(radius, units::precise::m);
          if (!converted) {
            return std::unexpected(ErrorMessage(converted.error()));
          }
          add("radius", *converted);
          add("vertexCount", static_cast<double>(v.Size()));
          break;
        }
        result.canInsertVertex =
            v.Size() >= 2 && InlinePolygonVertices(tree).size() == v.Size();
        for (std::size_t i = 0; i < v.Size(); ++i) {
          const auto prefix = "vertex." + std::to_string(i) + ".";
          add(prefix + "x", v.At(i).X().value());
          add(prefix + "y", v.At(i).Y().value());
        }
        break;
      }
      case VariableType::Quantity:
        break;
    }
    return result;
  } catch (const chaiscript::exception::eval_error& error) {
    return std::unexpected(error.reason);
  } catch (const std::invalid_argument& error) {
    return std::unexpected(error.what());
  }
}

std::expected<std::string, std::string> EvaluationContext::InsertPolygonVertex(
    std::string_view source, std::size_t edgeIndex) const {
  if (const auto valid = CheckPolygonEditing(*this, source, "insertion");
      !valid) {
    return std::unexpected(valid.error());
  }
  try {
    const auto polygon = EvaluatePolygon(source);
    if (edgeIndex >= polygon.Size()) {
      return std::unexpected("polygon edge index is out of range");
    }
    const auto& first = polygon.At(edgeIndex);
    const auto& second = polygon.At((edgeIndex + 1) % polygon.Size());
    const auto x = std::midpoint(first.X().value(), second.X().value());
    const auto y = std::midpoint(first.Y().value(), second.Y().value());
    const auto inserted = "Translation(" + FormatComponent(x, "m") + ", " +
                          FormatComponent(y, "m") + ")";
    const auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    const auto vertices = InlinePolygonVertices(tree);
    auto rewritten = tree.Print();
    if (edgeIndex + 1 < vertices.size()) {
      rewritten.insert(tree.Span(vertices[edgeIndex + 1].get()).begin,
                       inserted + ", ");
    } else {
      rewritten.insert(tree.Span(vertices.back().get()).end, ", " + inserted);
    }
    if (const auto valid =
            CheckPolygonRewrite(*this, rewritten, true,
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

std::expected<std::string, std::string> EvaluationContext::RemovePolygonVertex(
    std::string_view source, std::size_t vertexIndex) const {
  if (const auto valid = CheckPolygonEditing(*this, source, "removal");
      !valid) {
    return std::unexpected(valid.error());
  }
  try {
    const auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    const auto vertices = InlinePolygonVertices(tree);
    if (vertices.size() <= 3) {
      return std::unexpected("a polygon must retain at least three vertices");
    }
    if (vertexIndex >= vertices.size()) {
      return std::unexpected("polygon vertex index is out of range");
    }
    const auto target = tree.Span(vertices[vertexIndex].get());
    const bool last = vertexIndex + 1 == vertices.size();
    const auto neighbor =
        tree.Span(vertices[last ? vertexIndex - 1 : vertexIndex + 1].get());
    const auto separator =
        SourceSeparator(tree.Print(), last ? neighbor.end : target.end,
                        last ? target.begin : neighbor.begin, ',');
    if (!separator) {
      return std::unexpected("could not identify polygon vertex separator");
    }
    auto rewritten = tree.Print();
    const auto begin = last ? *separator : target.begin;
    const auto end = last ? target.end : *separator + 1;
    rewritten.erase(begin, end - begin);
    if (const auto valid =
            CheckPolygonRewrite(*this, rewritten, false,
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

std::expected<std::string, std::string> EvaluationContext::EditGeometryHandles(
    std::string_view source,
    std::span<const GeometryComponentEdit> edits) const {
  const auto analysis = AnalyzeGeometryHandles(source);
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
    if ((edit.id == "radius" || edit.id.starts_with("size.")) &&
        (edit.value < 0 ||
         ((analysis->type == VariableType::Ellipse || edit.id == "radius") &&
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
    const auto tree = choreo::expression::SyntaxTree::Parse(
        std::string(source), choreo::expression::QuantityParseOptions());
    const auto nodes = FindGeometryNodes(
        tree, analysis->type, *this,
        [this](std::string_view path) { return HasGeometryVariable(path); });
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
      const auto unit = GeometryComponentUnit(edit.id);
      if (node->second.offsetSign != 0) {
        const auto span = tree.Span(*node->second.node);
        const auto offset = Evaluate(std::string_view{tree.Print()}.substr(
                                         span.begin, span.end - span.begin),
                                     unit);
        const auto converted = In(offset, unit);
        if (!converted) {
          return std::unexpected(ErrorMessage(converted.error()));
        }
        replacement =
            *converted +
            node->second.offsetSign *
                (edit.value - components.find(edit.id)->second->value);
        if (!std::isfinite(replacement)) {
          return std::unexpected("geometry offset must be finite");
        }
      }
      const auto& target = UnwrapGeometryNode(*node->second.node);
      const auto span = tree.Span(target);
      if (std::signbit(replacement) && node->second.rightOffsetExpression) {
        const auto& expression = *node->second.rightOffsetExpression;
        const auto children = expression.get_children();
        const auto left = tree.Span(children[0].get());
        const auto right = tree.Span(children[1].get());
        const auto op = SourceSeparator(tree.Print(), left.end, right.begin,
                                        expression.text[0]);
        if (!op) {
          return std::unexpected("could not identify geometry offset operator");
        }
        replacements.push_back(
            {*op, *op + 1, expression.text == "+" ? "-" : "+"});
        replacement = -replacement;
      }
      auto text =
          FormatComponent(replacement, edit.id == "vertexCount"       ? ""
                                       : edit.id.ends_with("heading") ? "rad"
                                                                      : "m");
      if (text.starts_with('-') && span.begin > 0 &&
          (tree.Print()[span.begin - 1] == '+' ||
           tree.Print()[span.begin - 1] == '-')) {
        text.insert(0, " ");
      }
      replacements.push_back({span.begin, span.end, std::move(text)});
    }
    // All spans refer to the original tree; assemble them without shifting
    // later spans.
    std::sort(replacements.begin(), replacements.end(),
              [](const auto& a, const auto& b) { return a.begin < b.begin; });
    std::string rewritten;
    rewritten.reserve(tree.Print().size());
    std::size_t cursor = 0;
    for (const auto& replacement : replacements) {
      if (replacement.begin < cursor || replacement.end < replacement.begin ||
          replacement.end > tree.Print().size()) {
        return std::unexpected("overlapping or invalid geometry edit spans");
      }
      rewritten.append(tree.Print(), cursor, replacement.begin - cursor);
      rewritten.append(replacement.text);
      cursor = replacement.end;
    }
    rewritten.append(tree.Print(), cursor, std::string::npos);
    const auto updated = AnalyzeGeometryHandles(rewritten);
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
