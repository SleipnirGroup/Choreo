// Copyright (c) Choreo contributors

#include "choreo/expression/service/service.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
using Json = wpi::util::json;
constexpr std::string_view kUri = "expression://independent/editor";

void Require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

std::vector<Json> Complete(wpilib::expression::ExpressionService& service,
                           std::string_view text, bool snippets = false) {
  std::vector<Json> messages;
  const auto send = [&](const Json& result) { messages.push_back(result); };
  service.Receive(
      Json::object(
          "jsonrpc", "2.0", "id", 1, "method", "initialize", "params",
          Json::object(
              "capabilities",
              Json::object(
                  "textDocument",
                  Json::object(
                      "completion",
                      Json::object("completionItem",
                                   Json::object("snippetSupport", snippets))))))
          .to_string(),
      send);
  service.Receive(
      Json::object(
          "jsonrpc", "2.0", "method", "textDocument/didOpen", "params",
          Json::object("textDocument",
                       Json::object("uri", kUri, "languageId", "expression",
                                    "version", 1, "text", text)))
          .to_string(),
      send);
  messages.clear();
  service.Receive(
      Json::object(
          "jsonrpc", "2.0", "id", 2, "method", "textDocument/completion",
          "params",
          Json::object("textDocument", Json::object("uri", kUri), "position",
                       Json::object("line", 0, "character", text.size())))
          .to_string(),
      send);
  return messages.at(0).at("result").at("items").get_array();
}

bool Contains(const std::vector<Json>& items, std::string_view label) {
  for (const auto& item : items) {
    if (item.at("label").get_string() == label) {
      return true;
    }
  }
  return false;
}

Json Request(wpilib::expression::ExpressionService& service,
             std::string_view method, Json params) {
  std::vector<Json> messages;
  service.Receive(Json::object("jsonrpc", "2.0", "id", 1, "method", method,
                               "params", std::move(params))
                      .to_string(),
                  [&](const Json& response) { messages.push_back(response); });
  return messages.at(0);
}

void Initialize(wpilib::expression::ExpressionService& service) {
  const auto response = Request(service, "initialize",
                                Json::object("capabilities", Json::object()));
  Require(response.contains("result"), "Initialization must succeed");
}
}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
#endif
  try {
    if (argc != 2) {
      throw std::invalid_argument("Expected a test case");
    }
    const std::string_view test{argv[1]};
    wpilib::expression::ExpressionService service;
    if (test == "geometry-completion") {
      Require(Contains(Complete(service, "Pos"), "Pose(x, y, heading)"),
              "WPILib geometry constructors must be available through LSP");
    } else if (test.starts_with("constructor-overloads-")) {
      struct ConstructorCase {
        std::string_view name;
        std::size_t count;
        std::string_view preferred;
        std::string_view resultType;
      };
      constexpr std::array cases{
          ConstructorCase{"Pose", 9, "Pose(x, y, heading)", "Pose"},
          ConstructorCase{"Translation", 4, "Translation(x, y)", "Translation"},
          ConstructorCase{"Rotation", 3, "Rotation(angle)", "Rotation"},
          ConstructorCase{"Transform", 10, "Transform(x, y, heading)",
                          "Transform"},
          ConstructorCase{"Rectangle", 4, "Rectangle(x, y, width, height)",
                          "Rectangle"},
          ConstructorCase{"Ellipse", 6, "Ellipse(x, y, xSemiAxis, ySemiAxis)",
                          "Ellipse"},
          ConstructorCase{"Inscribed", 2,
                          "Inscribed(x, y, heading, radius, vertexCount)",
                          "Polygon"},
          ConstructorCase{"Circumscribed", 2,
                          "Circumscribed(x, y, heading, radius, vertexCount)",
                          "Polygon"}};
      const auto name =
          test.substr(std::string_view{"constructor-overloads-"}.size());
      const auto selected =
          std::find_if(cases.begin(), cases.end(),
                       [&](const auto& entry) { return entry.name == name; });
      Require(selected != cases.end(), "Unknown constructor overload test");
      auto items = Complete(service, name, true);
      const auto otherFunction = [&](const auto& item) {
        return !item.at("label").get_string().starts_with(std::string{name} +
                                                          "(");
      };
      std::erase_if(items, otherFunction);
      Require(items.size() == selected->count,
              "Every distinct constructor overload must be selectable");
      Require(items.front().at("label").get_string() == selected->preferred,
              "The flat constructor form must remain the first option");
      wpilib::expression::ExpressionService plainService;
      auto plainItems = Complete(plainService, name);
      std::erase_if(plainItems, otherFunction);
      Require(plainItems.size() == items.size(),
              "Plain-text clients must receive the same overload options");
      std::vector<std::string> labels;
      for (std::size_t index = 0; index < items.size(); ++index) {
        const auto& item = items[index];
        const auto label = item.at("label").get_string();
        Require(std::find(labels.begin(), labels.end(), label) == labels.end(),
                "Overload labels must be unique");
        labels.push_back(label);
        Require(item.at("insertTextFormat").get_number() == 2,
                "Each overload must be sent as an LSP snippet");
        const auto snippet = item.at("textEdit").at("newText").get_string();
        Require(snippet.ends_with("$0"),
                "Each overload snippet must have a final tab stop");
        std::string expression;
        std::size_t offset = 0;
        std::size_t tabStop = 1;
        while (offset < snippet.size() - 2) {
          if (snippet.compare(offset, 2, "${") == 0) {
            const auto marker = "${" + std::to_string(tabStop++) + ":";
            Require(snippet.compare(offset, marker.size(), marker) == 0,
                    "Argument tab stops must be sequential");
            const auto end = snippet.find('}', offset + marker.size());
            Require(end != std::string::npos,
                    "Each argument tab stop must contain a default");
            expression += snippet.substr(offset + marker.size(),
                                         end - offset - marker.size());
            offset = end + 1;
          } else {
            expression += snippet[offset++];
          }
        }
        const auto analysis = service.Analyze(expression);
        Require(
            analysis.value.has_value() && !analysis.diagnostic,
            "Every overload's snippet defaults must evaluate successfully: " +
                expression);
        Require(
            plainItems[index].at("label").get_string() == label &&
                plainItems[index].at("insertTextFormat").get_number() == 1 &&
                plainItems[index].at("textEdit").at("newText").get_string() ==
                    expression,
            "Clients without snippet support must receive matching plain "
            "argument defaults for every overload");
        const auto preview = wpilib::expression::SerializeAnalysis(analysis);
        Require(
            preview.at("preview").at("type").get_string() ==
                selected->resultType,
            "Overload snippets must construct the advertised geometry type");
      }
    } else if (test.starts_with("getter-completion-")) {
      const auto name =
          test.substr(std::string_view{"getter-completion-"}.size());
      const auto items = Complete(service, "Pose()." + std::string{name});
      Require(items.size() == 1 && Contains(items, name),
              "Geometry getters must remain available as methods when their "
              "names also name a constructor");
      Require(items.front().at("textEdit").at("newText").get_string() ==
                  std::string{name} + "()",
              "Getter completion must not insert constructor arguments");
    } else if (test == "unsupported-twist") {
      const auto items = Complete(service, "Twist");
      Require(std::none_of(items.begin(), items.end(),
                           [](const auto& item) {
                             return item.at("label").get_string().starts_with(
                                 "Twist(");
                           }),
              "Removed geometry types must not be offered for completion");
      const auto analysis = service.Analyze("Twist(0 m, 0 m, 0 rad)");
      Require(!analysis.value && analysis.diagnostic.has_value(),
              "Removed geometry types must be rejected during analysis");
    } else if (test == "legacy-geometry-names") {
      for (const auto name : {"Pose", "Translation", "Rotation", "Transform",
                              "Twist", "Rectangle", "Ellipse", "Polygon"}) {
        const auto analysis = service.Analyze(std::string{name} + "2d()");
        Require(!analysis.value && analysis.diagnostic.has_value(),
                "Old geometry constructor names must be rejected, not aliased");
      }
    } else if (test == "declared-variables") {
      service.SetDeclaredVariables({{"robot", {"Pose", {}}}});
      Require(
          Contains(Complete(service, "robot."), "X"),
          "Declared geometry types must support completion without a value");
    } else if (test == "analysis") {
      const auto result = service.Analyze("2 m + 3 m");
      Require(result.value.has_value() && result.dimension.has_value() &&
                  !result.diagnostic.has_value(),
              "The service must analyze WPILib quantities independently");
    } else if (test == "constant-collision") {
      bool rejected = false;
      try {
        service.SetDeclaredVariables({{"pi.x", {"Pose", {}}}});
      } catch (const std::invalid_argument&) {
        rejected = true;
      }
      Require(rejected, "Declarations must not shadow a constant namespace");
      Require(Contains(Complete(service, "p"), "pi"),
              "A rejected replacement must preserve the default constants");
    } else if (test == "context-isolation") {
      wpilib::expression::ExpressionService other;
      service.SetDeclaredVariables({{"robot", {"Pose", {}}}});
      Require(!Contains(Complete(other, "rob"), "robot"),
              "Service instances must keep declarations isolated");
    } else if (test == "rpc-analysis") {
      Initialize(service);
      const auto response =
          Request(service, "expression/analyze",
                  Json::object("expression", "Pose(1 m, 2 m, 0 deg)"));
      Require(
          response.at("result").at("preview").at("type").get_string() == "Pose",
          "RPC analysis must serialize geometry previews");
      Require(response.at("result").at("preview").at("value").is_object(),
              "RPC geometry preview must contain a structured value");
    } else if (test == "rpc-variables" || test == "rpc-invalid-variables") {
      Initialize(service);
      const auto variables = Json::array(
          Json::object("id", "width-id", "name", "width", "expression", "2 m"));
      Require(Request(service, "expression/setVariables",
                      Json::object("variables", variables))
                  .contains("result"),
              "RPC variables must be accepted");
      if (test == "rpc-invalid-variables") {
        const auto invalid = Json::array(Json::object(
            "id", "width-id", "name", "width", "expression", "missing"));
        Require(Request(service, "expression/setVariables",
                        Json::object("variables", invalid))
                    .contains("error"),
                "Invalid replacement must be reported");
      }
      const auto result = Request(service, "expression/analyze",
                                  Json::object("expression", "width + 1 m"));
      Require(result.at("result").at("preview").at("value").get_number() == 3,
              "Analysis must use the last valid variable context");
    } else if (test == "rpc-declarations") {
      Initialize(service);
      const auto declarations =
          Json::object("robot", Json::object("type", "Pose"));
      Require(Request(service, "expression/setDeclarations",
                      Json::object("variables", declarations))
                  .contains("result"),
              "Declared types must be accepted without initializers");
      const auto result = Request(service, "expression/analyze",
                                  Json::object("expression", "robot"));
      Require(result.at("result").at("status").get_string() == "invalid",
              "Declaring a symbol must not invent an evaluated value");
    } else if (test == "rpc-unknown-dimension") {
      Initialize(service);
      const auto declarations =
          Json::object("length", Json::object("type", "Quantity", "dimension",
                                              Json::object("meters", 0)));
      const auto response = Request(service, "expression/setDeclarations",
                                    Json::object("variables", declarations));
      Require(response.contains("error"),
              "Unknown dimension names must be rejected even for zero powers");
    } else if (test == "native-unknown-dimension") {
      bool rejected = false;
      try {
        service.SetDeclaredVariables(
            {{"length",
              {"Quantity",
               choreo::expression::completion::Dimension{{"meters", 1}}}}});
      } catch (const std::invalid_argument&) {
        rejected = true;
      }
      Require(rejected,
              "Native declarations must reject unknown dimension names");
    } else if (test == "rpc-removed-pose-analysis" ||
               test == "rpc-removed-pose-edit") {
      Initialize(service);
      const auto method = test == "rpc-removed-pose-analysis"
                              ? "expression/analyzePoseHandles"
                              : "expression/editPoseHandle";
      const auto response = Request(service, method, Json::object());
      Require(response.at("error").at("code").get_int() == -32601,
              "Removed pose handle RPC must report method not found");
    } else if (test == "rpc-geometry-handles") {
      Initialize(service);
      Require(
          Request(service, "expression/setVariables",
                  Json::object("variables", Json::array(Json::object(
                                                "id", "width", "name", "width",
                                                "expression", "2 m"))))
              .contains("result"),
          "Variables must be accepted");
      const auto response = Request(
          service, "expression/analyzeGeometryHandles",
          Json::object("expression",
                       "Rectangle(Pose(width, 1 m, 90 deg), 3 m, 2 m)"));
      const auto& result = response.at("result");
      Require(result.at("type").get_string() == "Rectangle",
              "Geometry analysis must return the evaluated type");
      Require(result.at("representation").get_string() == "standard",
              "Geometry analysis must report its constructor representation");
      const auto handle = result.at("handleId").get_string();
      const auto edits =
          Json::array(Json::object("id", "size.x", "value", 4.0));
      const auto edited =
          Request(service, "expression/editGeometryHandle",
                  Json::object("handleId", handle, "edits", edits));
      Require(edited.at("result").at("expression").get_string().find("width") !=
                  std::string::npos,
              "Geometry edit must preserve untouched variable references");
      const auto locked =
          Json::array(Json::object("id", "center.x", "value", 4.0));
      Require(Request(service, "expression/editGeometryHandle",
                      Json::object("handleId", handle, "edits", locked))
                  .contains("error"),
              "Variable-dependent geometry components must remain locked");
    } else if (test == "rpc-regular-polygons") {
      Initialize(service);
      for (const auto function : {"Inscribed", "Circumscribed"}) {
        const auto expression =
            std::string{function} + "(Pose(1 m, 2 m, 0 rad), 1 m, 5)";
        const auto response =
            Request(service, "expression/analyzeGeometryHandles",
                    Json::object("expression", expression));
        const auto& result = response.at("result");
        const auto representation =
            std::string_view{function} == "Inscribed"
                ? "regular-polygon-inscribed-circle"
                : "regular-polygon-circumscribed-circle";
        Require(
            result.at("type").get_string() == "Polygon" &&
                result.at("representation").get_string() == representation &&
                result.at("components").get_array().size() == 5 &&
                !result.at("canInsertVertex").get_bool(),
            "Regular polygon RPC must retain Polygon and expose parameter "
            "handles");
        const auto edited = Request(
            service, "expression/editGeometryHandle",
            Json::object(
                "handleId", result.at("handleId").get_string(), "edits",
                Json::array(Json::object("id", "vertexCount", "value", 4))));
        Require(
            edited.at("result").at("expression").get_string().ends_with(", 4)"),
            "Regular polygon vertex count must be rewritten without length "
            "units");
      }
    } else if (test == "rpc-locked-circle-representation") {
      Initialize(service);
      Require(
          Request(service, "expression/setVariables",
                  Json::object("variables", Json::array(Json::object(
                                                "id", "width", "name", "width",
                                                "expression", "2 m"))))
              .contains("result"),
          "Variables must be accepted");
      const auto response = Request(
          service, "expression/analyzeGeometryHandles",
          Json::object("expression", "Ellipse(Translation(1 m, 2 m), width)"));
      const auto& result = response.at("result");
      Require(result.at("representation").get_string() == "circle",
              "A locked radius must still use the circle representation");
      bool foundRadius = false;
      for (const auto& component : result.at("components").get_array()) {
        if (component.at("id").get_string() == "radius") {
          foundRadius = !component.at("editable").get_bool();
        }
      }
      Require(foundRadius, "A variable radius must be reported as locked");
    } else if (test == "rpc-geometry-offset") {
      Initialize(service);
      Require(
          Request(service, "expression/setVariables",
                  Json::object("variables", Json::array(Json::object(
                                                "id", "width", "name", "width",
                                                "expression", "2 m"))))
              .contains("result"),
          "Variables must be accepted");
      const auto response =
          Request(service, "expression/analyzeGeometryHandles",
                  Json::object("expression", "Translation(1 m - width, 0 m)"));
      const auto& result = response.at("result");
      Require(result.at("components").get_array()[0].at("editable").get_bool(),
              "A variable offset must be editable");
      const auto edits = Json::array(Json::object("id", "x", "value", 3.0));
      const auto edited = Request(
          service, "expression/editGeometryHandle",
          Json::object("handleId", result.at("handleId"), "edits", edits));
      Require(
          edited.at("result").at("expression").get_string().find("- width") !=
              std::string::npos,
          "Editing an offset must preserve the variable and operator");
    } else if (test == "rpc-polygon-insertion") {
      Initialize(service);
      const auto analysis =
          Request(service, "expression/analyzeGeometryHandles",
                  Json::object("expression",
                               "[Translation(0 m, 0 m), Translation(4 m, 2 m), "
                               "Translation(0 m, 4 m)]"));
      const auto& result = analysis.at("result");
      Require(result.at("canInsertVertex").get_bool(),
              "Inline polygons must expose vertex insertion");
      const auto handle = result.at("handleId").get_string();
      const auto inserted =
          Request(service, "expression/insertPolygonVertex",
                  Json::object("handleId", handle, "edgeIndex", 0));
      Require(inserted.at("result")
                      .at("expression")
                      .get_string()
                      .find("Translation(2 m, 1 m)") != std::string::npos,
              "Polygon insertion must return the midpoint");
      for (double index : {-1.0, 0.5, 3.0}) {
        Require(Request(service, "expression/insertPolygonVertex",
                        Json::object("handleId", handle, "edgeIndex", index))
                    .contains("error"),
                "Invalid edge indices must be rejected");
      }
      Require(Request(service, "expression/setVariables",
                      Json::object("variables", Json::array()))
                  .contains("result"),
              "Context replacement must succeed");
      Require(Request(service, "expression/insertPolygonVertex",
                      Json::object("handleId", handle, "edgeIndex", 0))
                  .contains("error"),
              "Context replacement must invalidate insertion handles");
    } else if (test == "rpc-polygon-removal") {
      Initialize(service);
      const auto response = Request(
          service, "expression/analyzeGeometryHandles",
          Json::object("expression",
                       "[Translation(0 m, 0 m), Translation(4 m, 0 m), "
                       "Translation(4 m, 4 m), Translation(0 m, 4 m)]"));
      const auto handle = response.at("result").at("handleId").get_string();
      const auto removed =
          Request(service, "expression/removePolygonVertex",
                  Json::object("handleId", handle, "vertexIndex", 1));
      Require(removed.at("result")
                      .at("expression")
                      .get_string()
                      .find("Translation(4 m, 0 m)") == std::string::npos,
              "Polygon removal must remove the selected vertex");
      for (double index : {-1.0, 0.5, 4.0}) {
        Require(Request(service, "expression/removePolygonVertex",
                        Json::object("handleId", handle, "vertexIndex", index))
                    .contains("error"),
                "Invalid vertex indices must be rejected");
      }
      Require(Request(service, "expression/setVariables",
                      Json::object("variables", Json::array()))
                  .contains("result"),
              "Context replacement must succeed");
      Require(Request(service, "expression/removePolygonVertex",
                      Json::object("handleId", handle, "vertexIndex", 0))
                  .contains("error"),
              "Context replacement must invalidate removal handles");
    } else if (test == "rpc-stale-geometry-handles") {
      Initialize(service);
      const auto analysis =
          Request(service, "expression/analyzeGeometryHandles",
                  Json::object("expression", "Ellipse(Pose(), 2 m, 1 m)"));
      const auto handle = analysis.at("result").at("handleId").get_string();
      Require(Request(service, "expression/setVariables",
                      Json::object("variables", Json::array()))
                  .contains("result"),
              "Context replacement must succeed");
      const auto edits =
          Json::array(Json::object("id", "size.x", "value", 3.0));
      Require(Request(service, "expression/editGeometryHandle",
                      Json::object("handleId", handle, "edits", edits))
                  .contains("error"),
              "Context replacement must invalidate old geometry handles");
    } else if (test == "rpc-invalid-params") {
      Initialize(service);
      const auto response = Request(service, "expression/setDeclarations",
                                    Json::object("variables", 42));
      Require(response.contains("error"),
              "Malformed service parameters must return a JSON-RPC error");
    } else {
      throw std::invalid_argument("Unknown test case");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
