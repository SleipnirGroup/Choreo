// Copyright (c) Choreo contributors

#include "wpilib-expression-service/service.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <choreo/expression/quantity.hpp>

namespace wpilib::expression {
namespace completion = choreo::expression::completion;
namespace {

using Json = wpi::util::json;
constexpr std::size_t kMaxGeometryHandles = 256;

completion::Dimension Dimension(const units::precise_unit& unit) {
  const auto base = unit.base_units();
  completion::Dimension result;
  const auto add = [&](std::string name, int exponent) {
    if (exponent != 0) {
      result.emplace(std::move(name), exponent);
    }
  };
  add("meter", base.meter());
  add("kilogram", base.kg());
  add("second", base.second());
  add("ampere", base.ampere());
  add("kelvin", base.kelvin());
  add("mole", base.mole());
  add("candela", base.candela());
  add("currency", base.currency());
  add("count", base.count());
  add("radian", base.radian());
  return result;
}

std::string TypeName(VariableType type) {
  switch (type) {
    case VariableType::Quantity:
      return "Quantity";
    case VariableType::Pose:
      return "Pose";
    case VariableType::Translation:
      return "Translation";
    case VariableType::Polygon:
      return "Polygon";
    case VariableType::Rotation:
      return "Rotation";
    case VariableType::Transform:
      return "Transform";
    case VariableType::Twist:
      return "Twist";
    case VariableType::Rectangle:
      return "Rectangle";
    case VariableType::Ellipse:
      return "Ellipse";
  }
  throw std::invalid_argument("Unknown expression variable type");
}

std::string RepresentationName(GeometryRepresentation representation) {
  switch (representation) {
    case GeometryRepresentation::Standard:
      return "standard";
    case GeometryRepresentation::RectangleCorners:
      return "rectangle-corners";
    case GeometryRepresentation::Circle:
      return "circle";
    case GeometryRepresentation::RegularPolygonInscribedCircle:
      return "regular-polygon-inscribed-circle";
    case GeometryRepresentation::RegularPolygonCircumscribedCircle:
      return "regular-polygon-circumscribed-circle";
  }
  throw std::invalid_argument("Unknown geometry representation");
}

Json SerializeValue(const VariableValue& value) {
  return std::visit(
      [](const auto& item) -> Json {
        using T = std::remove_cvref_t<decltype(item)>;
        if constexpr (std::is_same_v<T, units::precise_measurement>) {
          const auto si = item.value() * item.units().multiplier();
          if (!std::isfinite(si)) {
            throw std::invalid_argument("Expression result must be finite");
          }
          return Json{si};
        } else if constexpr (std::is_same_v<T, wpi::math::Transform2d>) {
          return Json::object("translation", item.Translation(), "rotation",
                              item.Rotation());
        } else if constexpr (std::is_same_v<T, wpi::math::Twist2d>) {
          return Json::object("dx", item.dx.value(), "dy", item.dy.value(),
                              "dtheta", item.dtheta.value());
        } else if constexpr (std::is_same_v<T, wpi::math::Rectangle2d>) {
          return Json::object("center", item.Center(), "xWidth",
                              item.XWidth().value(), "yWidth",
                              item.YWidth().value());
        } else if constexpr (std::is_same_v<T, wpi::math::Ellipse2d>) {
          return Json::object("center", item.Center(), "xSemiAxis",
                              item.XSemiAxis().value(), "ySemiAxis",
                              item.YSemiAxis().value());
        } else {
          return Json{item};
        }
      },
      value);
}

completion::Dimension ParseDimension(const Json& value) {
  completion::Dimension dimension;
  for (const auto& [name, exponent] : value.get_object()) {
    if (!completion::IsDimensionBaseUnit(name) || !exponent.is_number() ||
        !std::isfinite(exponent.get_number()) ||
        std::abs(exponent.get_number()) > 16 ||
        std::floor(exponent.get_number()) != exponent.get_number()) {
      throw std::invalid_argument("Invalid dimension exponent");
    }
    if (exponent.get_number() != 0) {
      dimension.emplace(name, static_cast<int>(exponent.get_number()));
    }
  }
  return dimension;
}

}  // namespace

completion::Catalog MakeCompletionCatalog(const ExpressionMetadata& metadata,
                                          const DeclaredVariables& variables) {
  completion::Catalog catalog;
  catalog.types = {
      {"Length", {"Quantity", completion::Dimension{{"meter", 1}}}},
      {"Angle", {"Quantity", completion::Dimension{{"radian", 1}}}},
      {"Area", {"Quantity", completion::Dimension{{"meter", 2}}}},
      {"bool", {"Boolean", {}}},
      {"double", {"Quantity", completion::Dimension{}}},
      {"float", {"Quantity", completion::Dimension{}}},
      {"long_double", {"Quantity", completion::Dimension{}}}};
  for (const auto& [name, value] : choreo::expression::ConstantRegistry()) {
    catalog.variables.emplace(
        name, completion::Type{"Quantity", Dimension(value.units())});
  }
  for (const auto& [name, type] : variables) {
    if (type.dimension) {
      for (const auto& entry : *type.dimension) {
        if (!completion::IsDimensionBaseUnit(entry.first)) {
          throw std::invalid_argument("Unknown dimension base unit: " +
                                      entry.first);
        }
      }
    }
    const auto rootEnd = name.find_first_of(".:");
    const auto root = name.substr(0, rootEnd);
    if (choreo::expression::ConstantRegistry().contains(root)) {
      throw std::invalid_argument(
          "Declared variable conflicts with constant: " + name);
    }
    if (!catalog.variables.emplace(name, type).second) {
      throw std::invalid_argument(
          "Declared variable conflicts with constant: " + name);
    }
  }
  for (const auto& [name, unit] : metadata.unitDimensions) {
    catalog.units.emplace(name, completion::Type{"Quantity", Dimension(unit)});
  }
  for (const auto& function : metadata.functions) {
    catalog.functions.push_back({function.name, function.returnType,
                                 function.parameterTypes, function.variadic,
                                 function.parameterNames, function.isMethod});
  }
  return catalog;
}

DeclaredVariables DeclaredVariablesFromMetadata(
    const ExpressionMetadata& metadata) {
  DeclaredVariables variables;
  for (const auto& variable : metadata.variables) {
    const auto& definition = variable.definition;
    const auto name = definition.namespacePath.empty()
                          ? definition.name
                          : definition.namespacePath + "." + definition.name;
    std::optional<completion::Dimension> dimension;
    if (variable.dimension) {
      dimension = Dimension(*variable.dimension);
    }
    if (!variables
             .emplace(name, completion::Type{TypeName(variable.type),
                                             std::move(dimension)})
             .second) {
      throw std::invalid_argument("Duplicate declared variable: " + name);
    }
  }
  return variables;
}

Json SerializeAnalysis(const ExpressionAnalysis& analysis) {
  Json dependencies = Json::array();
  for (const auto& id : analysis.dependencies) {
    dependencies.get_array().push_back(id);
  }
  Json result =
      Json::object("status", "valid", "dependencies", std::move(dependencies));
  if (analysis.diagnostic) {
    using Kind = ExpressionDiagnostic::Kind;
    const auto kind = analysis.diagnostic->kind;
    result["status"] = kind == Kind::Incomplete ? "incomplete" : "invalid";
    std::string_view diagnosticKind;
    if (kind == Kind::Incomplete) {
      diagnosticKind = "incomplete";
    } else if (kind == Kind::Syntax) {
      diagnosticKind = "syntax";
    } else {
      diagnosticKind = "evaluation";
    }
    Json diagnostic = Json::object("kind", diagnosticKind, "message",
                                   analysis.diagnostic->message);
    if (analysis.diagnostic->offset) {
      diagnostic["offset"] = *analysis.diagnostic->offset;
    }
    result["diagnostic"] = std::move(diagnostic);
  } else if (analysis.value) {
    if (const auto* boolean = std::get_if<bool>(&*analysis.value)) {
      result["preview"] = Json::object("type", "Boolean", "value", *boolean);
    } else {
      const auto& value = std::get<VariableValue>(*analysis.value);
      Json preview = Json::object(
          "type", TypeName(static_cast<VariableType>(value.index())), "value",
          SerializeValue(value));
      if (analysis.dimension) {
        const auto base = analysis.dimension->base_units();
        preview["dimension"] = Json::object(
            "meter", base.meter(), "kilogram", base.kg(), "second",
            base.second(), "ampere", base.ampere(), "kelvin", base.kelvin(),
            "mole", base.mole(), "candela", base.candela(), "currency",
            base.currency(), "count", base.count(), "radian", base.radian());
      }
      result["preview"] = std::move(preview);
    }
  }
  return result;
}

ExpressionService::ExpressionService(EvaluationContext context)
    : m_context(std::move(context)),
      m_variables(
          DeclaredVariablesFromMetadata(m_context.GetExpressionMetadata())) {}

void ExpressionService::SetContext(EvaluationContext context) {
  m_context = std::move(context);
  m_geometryHandles.clear();
}

void ExpressionService::SetDeclaredVariables(DeclaredVariables variables) {
  // Validate before replacing the current declarations.
  MakeCompletionCatalog(m_context.GetExpressionMetadata(), variables);
  m_variables = std::move(variables);
}

ExpressionAnalysis ExpressionService::Analyze(
    std::string_view expression) const {
  return m_context.Analyze(expression);
}

void ExpressionService::Receive(
    std::string_view message,
    const choreo::expression::LanguageServer::Sender& send) {
  Json request;
  try {
    request = Json::parse_or_throw(message);
  } catch (const std::exception&) {
    m_server.Receive(
        message,
        [this](std::string_view) {
          return MakeCompletionCatalog(m_context.GetExpressionMetadata(),
                                       m_variables);
        },
        send);
    return;
  }
  if (request.is_object() && request.contains("jsonrpc") &&
      request.at("jsonrpc").is_string() &&
      request.at("jsonrpc").get_string() == "2.0" &&
      request.contains("method") && request.at("method").is_string()) {
    const auto method = request.at("method").get_string();
    if (method == "expression/analyze" || method == "expression/setVariables" ||
        method == "expression/setDeclarations" ||
        method == "expression/analyzeGeometryHandles" ||
        method == "expression/editGeometryHandle" ||
        method == "expression/insertPolygonVertex" ||
        method == "expression/removePolygonVertex") {
      const bool hasId = request.contains("id");
      if (hasId && !request.at("id").is_string() &&
          !request.at("id").is_number() && !request.at("id").is_null()) {
        send(Json::object("jsonrpc", "2.0", "id", nullptr, "error",
                          Json::object("code", -32600, "message",
                                       "Invalid JSON-RPC request")));
        return;
      }
      const auto fail = [&](int code, std::string_view explanation) {
        if (hasId) {
          send(
              Json::object("jsonrpc", "2.0", "id", request.at("id"), "error",
                           Json::object("code", code, "message", explanation)));
        } else {
          send(Json::object("jsonrpc", "2.0", "method", "window/logMessage",
                            "params",
                            Json::object("type", 1, "message", explanation)));
        }
      };
      if (!m_server.IsReady()) {
        fail(-32002, "Language server is not initialized or has shut down");
        return;
      }
      try {
        const auto& params = request.at("params");
        const auto rememberHandle = [&](const std::string& expression) {
          if (m_nextGeometryHandle ==
              std::numeric_limits<std::uint64_t>::max()) {
            throw std::invalid_argument(
                "Geometry handle identifiers exhausted");
          }
          if (m_geometryHandles.size() >= kMaxGeometryHandles) {
            m_geometryHandles.erase(m_geometryHandles.begin());
          }
          const auto id = ++m_nextGeometryHandle;
          m_geometryHandles.emplace(id, expression);
          return std::to_string(id);
        };
        const auto findHandle = [&]() -> const std::string& {
          const auto& handleId = params.at("handleId").get_string();
          std::uint64_t id = 0;
          const auto parsed = std::from_chars(
              handleId.data(), handleId.data() + handleId.size(), id);
          if (parsed.ec != std::errc{} ||
              parsed.ptr != handleId.data() + handleId.size()) {
            throw std::invalid_argument("Invalid geometry handle identifier");
          }
          const auto handle = m_geometryHandles.find(id);
          if (handle == m_geometryHandles.end()) {
            throw std::invalid_argument("Geometry handle is stale or unknown");
          }
          return handle->second;
        };
        Json result = nullptr;
        if (method == "expression/analyze") {
          result =
              SerializeAnalysis(Analyze(params.at("expression").get_string()));
        } else if (method == "expression/analyzeGeometryHandles") {
          const auto& expression = params.at("expression").get_string();
          const auto analysis = m_context.AnalyzeGeometryHandles(expression);
          if (!analysis) {
            throw std::invalid_argument(analysis.error());
          }
          const auto id = rememberHandle(expression);
          auto components = Json::array();
          for (const auto& component : analysis->components) {
            components.get_array().push_back(Json::object(
                "id", component.id, "value", component.value, "editable",
                component.editable, "reason", component.reason));
          }
          result = Json::object("handleId", id, "type",
                                TypeName(analysis->type), "representation",
                                RepresentationName(analysis->representation),
                                "components", std::move(components),
                                "canInsertVertex", analysis->canInsertVertex);
        } else if (method == "expression/editGeometryHandle" ||
                   method == "expression/insertPolygonVertex" ||
                   method == "expression/removePolygonVertex") {
          const auto& expression = findHandle();
          std::expected<std::string, std::string> edited;
          if (method == "expression/insertPolygonVertex" ||
              method == "expression/removePolygonVertex") {
            const bool inserting = method == "expression/insertPolygonVertex";
            const auto index =
                params.at(inserting ? "edgeIndex" : "vertexIndex").get_number();
            if (!std::isfinite(index) || index < 0 ||
                std::floor(index) != index ||
                index >= static_cast<double>(
                             std::numeric_limits<std::size_t>::max())) {
              throw std::invalid_argument("Invalid polygon index");
            }
            const auto vertexIndex = static_cast<std::size_t>(index);
            edited =
                inserting
                    ? m_context.InsertPolygonVertex(expression, vertexIndex)
                    : m_context.RemovePolygonVertex(expression, vertexIndex);
          } else {
            std::vector<GeometryComponentEdit> edits;
            for (const auto& component : params.at("edits").get_array()) {
              edits.push_back({component.at("id").get_string(),
                               component.at("value").get_number()});
            }
            if (edits.empty()) {
              throw std::invalid_argument("A geometry component is required");
            }
            edited = m_context.EditGeometryHandles(expression, edits);
          }
          if (!edited) {
            throw std::invalid_argument(edited.error());
          }
          result = Json::object("expression", *edited);
        } else if (method == "expression/setDeclarations") {
          DeclaredVariables variables;
          for (const auto& [name, value] :
               params.at("variables").get_object()) {
            completion::Type type{value.at("type").get_string(), {}};
            if (value.contains("dimension")) {
              type.dimension = ParseDimension(value.at("dimension"));
            }
            variables.emplace(name, std::move(type));
          }
          SetDeclaredVariables(std::move(variables));
        } else {
          std::vector<VariableDefinition> variables;
          for (const auto& item : params.at("variables").get_array()) {
            variables.push_back({item.at("id").get_string(),
                                 item.contains("namespacePath")
                                     ? item.at("namespacePath").get_string()
                                     : "",
                                 item.at("name").get_string(),
                                 item.at("expression").get_string(),
                                 {},
                                 {}});
          }
          auto context = m_context;
          context.SetVariables(std::move(variables));
          auto declarations =
              DeclaredVariablesFromMetadata(context.GetExpressionMetadata());
          MakeCompletionCatalog(context.GetExpressionMetadata(), declarations);
          m_context = std::move(context);
          m_variables = std::move(declarations);
          m_geometryHandles.clear();
        }
        if (hasId) {
          send(Json::object("jsonrpc", "2.0", "id", request.at("id"), "result",
                            std::move(result)));
        }
      } catch (const std::logic_error& error) {
        fail(-32602, error.what());
      }
      return;
    }
  }
  m_server.Receive(
      message,
      [this](std::string_view) {
        return MakeCompletionCatalog(m_context.GetExpressionMetadata(),
                                     m_variables);
      },
      send);
}

}  // namespace wpilib::expression
