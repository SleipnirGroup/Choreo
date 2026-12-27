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

void Require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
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
    if (test == "rpc-variable-document") {
      Initialize(service);
      const auto response = Request(
          service, "expression/setVariableDocument",
          Json::object("source",
                       "broken: Length = missing; good: Length = 2 m;"));
      Require(response.contains("result"), "Document request must succeed");
      Require(!response.at("result").at("diagnostics").get_array().empty(),
              "Invalid declaration must produce a diagnostic");
      Require(!service.Analyze("good").value.has_value(),
              "An invalid initial document must not publish any declarations");
      Require(!service.Analyze("broken").value.has_value(),
              "Invalid declaration must not be published");
      const auto initial = Request(
          service, "expression/setVariableDocument",
          Json::object("source", "width: Length = 2 m; good: Length = 2 m;"));
      Require(initial.at("result").at("diagnostics").get_array().empty(),
              "A valid document must publish");
      const auto published_snapshot = service.SnapshotContext();
      const auto geometry = Request(
          service, "expression/analyzeGeometryHandles",
          Json::object("expression", "Rectangle(0 m, 0 m, width, 2 m)"));
      const auto handle = geometry.at("result").at("handleId").get_string();
      const auto invalid =
          Request(service, "expression/setVariableDocument",
                  Json::object("source",
                               "broken: Length = missing; width: Length = 4 m; "
                               "added: Length = 5 m;"));
      Require(!invalid.at("result").at("diagnostics").get_array().empty() &&
                  !service.Analyze("added").value.has_value() &&
                  Request(service, "expression/analyze",
                          Json::object("expression", "width"))
                          .at("result")
                          .at("preview")
                          .at("value")
                          .get_number() == 2,
              "An invalid draft must retain the entire previous context");
      const std::string missing_source =
          "width: Length = 2 m\nbad: Length = 1 + * 2;";
      const auto missing = Request(service, "expression/setVariableDocument",
                                   Json::object("source", missing_source));
      const auto& missing_diagnostics =
          missing.at("result").at("diagnostics").get_array();
      const auto semicolon =
          std::find_if(missing_diagnostics.begin(), missing_diagnostics.end(),
                       [](const Json& item) {
                         return item.at("message").get_string() ==
                                "Expected ';' after declaration";
                       });
      Require(
          semicolon != missing_diagnostics.end() &&
              semicolon->at("start").get_int() ==
                  static_cast<std::int64_t>(missing_source.find("bad")) &&
              semicolon->at("end").get_int() ==
                  static_cast<std::int64_t>(missing_source.find("bad") + 3) &&
              missing_diagnostics.size() >= 2,
          "Missing semicolons must mark the next token without hiding errors");
      const auto edits =
          Json::array(Json::object("id", "size.y", "value", 3.0));
      Require(Request(service, "expression/editGeometryHandle",
                      Json::object("handleId", handle, "edits", edits))
                  .contains("result"),
              "An invalid draft must not invalidate existing geometry handles");
      const auto forward =
          Request(service, "expression/setVariableDocument",
                  Json::object("source",
                               "early: Length = later; later: Length = 3 m;"));
      Require(forward.contains("result") &&
                  !forward.at("result").at("diagnostics").get_array().empty() &&
                  !service.Analyze("early").value.has_value() &&
                  !service.Analyze("later").value.has_value() &&
                  service.Analyze("good").value.has_value(),
              "A forward reference must prevent the entire publication");
      const auto valid_qualified =
          Request(service, "expression/setVariableDocument",
                  Json::object("source",
                               "namespace field { width: Length = 2 m; "
                               "valid: Length = field.width; }"));
      Require(
          valid_qualified.at("result").at("diagnostics").get_array().empty() &&
              service.Analyze("field.valid").value.has_value(),
          "Qualified references must publish when the document is valid");
      Require(published_snapshot.evaluate("width").value() == 2 &&
                  !service.Analyze("width").value.has_value(),
              "Context snapshots must remain isolated from later publications");
      const auto qualified = Request(
          service, "expression/setVariableDocument",
          Json::object("source",
                       "namespace field { width: Length = 2 m; "
                       "valid: Length = field.width; "
                       "unqualified: Length = width; m: Length = 3 m; }"));
      Require(
          qualified.contains("result") &&
              !qualified.at("result").at("diagnostics").get_array().empty() &&
              service.Analyze("field.valid").value.has_value() &&
              !service.Analyze("field.unqualified").value.has_value() &&
              !service.Analyze("field.m").value.has_value(),
          "Document references must be qualified and built-ins reserved");
      const auto replacement =
          Request(service, "expression/setVariableDocument",
                  Json::object("source", "next: Length = 3 m;"));
      Require(replacement.contains("result") &&
                  service.Analyze("next").value.has_value() &&
                  !service.Analyze("field.valid").value.has_value(),
              "A document update must replace the prior context");
      const auto inferred = Request(
          service, "expression/setVariableDocument",
          Json::object("source", "next = 3 m; origin = Pose(next, 0 m);"));
      Require(inferred.at("result").at("diagnostics").get_array().empty(),
              "Inferred declarations must publish");
      const auto catalog =
          Request(service, "expression/catalog", Json::object());
      const auto& variables = catalog.at("result").at("variables");
      Require(variables.at("next").at("dimension").at("meter").get_int() == 1 &&
                  variables.at("origin").at("name").get_string() == "Pose",
              "Catalog must expose inferred dimensions and geometry types");
      const auto empty = Request(service, "expression/setVariableDocument",
                                 Json::object("source", ""));
      Require(empty.at("result").at("diagnostics").get_array().empty() &&
                  !service.Analyze("next").value.has_value(),
              "An empty valid document must clear published variables");
    } else if (test == "unsupported-twist") {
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
      Initialize(service);
      Require(Request(service, "expression/catalog", Json::object())
                  .at("result")
                  .at("variables")
                  .contains("robot"),
              "Declared geometry types must be available without a value");
    } else if (test == "rpc-lifecycle") {
      Require(Request(service, "expression/catalog", Json::object())
                      .at("error")
                      .at("code")
                      .get_int() == -32002,
              "Requests before initialization must fail");
      Require(Request(service, "initialize", nullptr)
                      .at("error")
                      .at("code")
                      .get_int() == -32602,
              "Invalid initialization parameters must fail");
      Initialize(service);
      Require(Request(service, "initialize", Json::object())
                      .at("error")
                      .at("code")
                      .get_int() == -32600,
              "Repeated initialization must fail");
      Require(Request(service, "textDocument/completion", Json::object())
                      .at("error")
                      .at("code")
                      .get_int() == -32601,
              "Removed editor methods must report method not found");
      Require(Request(service, "shutdown", Json::object()).contains("result"),
              "Shutdown must succeed");
      Require(Request(service, "expression/catalog", Json::object())
                      .at("error")
                      .at("code")
                      .get_int() == -32600,
              "Requests after shutdown must fail");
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
      Initialize(service);
      Require(Request(service, "expression/catalog", Json::object())
                  .at("result")
                  .at("variables")
                  .contains("pi"),
              "A rejected replacement must preserve the default constants");
    } else if (test == "context-isolation") {
      wpilib::expression::ExpressionService other;
      service.SetDeclaredVariables({{"robot", {"Pose", {}}}});
      Initialize(other);
      Require(!Request(other, "expression/catalog", Json::object())
                   .at("result")
                   .at("variables")
                   .contains("robot"),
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
      const auto invalid = Request(service, "expression/analyze",
                                   Json::object("expression", "1 + missing"));
      const auto& diagnostic = invalid.at("result").at("diagnostic");
      Require(diagnostic.at("offset").get_number() == 4 &&
                  diagnostic.at("endOffset").get_number() == 11,
              "RPC analysis must serialize the validation error range");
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
    } else if (test == "rpc-catalog") {
      Initialize(service);
      const auto variables = Json::array(
          Json::object("id", "width-id", "name", "width", "expression", "2 m"));
      Require(Request(service, "expression/setVariables",
                      Json::object("variables", variables))
                  .contains("result"),
              "Variables must be accepted");
      auto catalog =
          Request(service, "expression/catalog", Json::object()).at("result");
      const auto& width = catalog.at("variables").at("width");
      Require(width.at("name").get_string() == "Quantity" &&
                  width.at("dimension").at("meter").get_number() == 1 &&
                  !width.contains("value") && !width.contains("expression"),
              "Catalog must expose declared types, not initializer values");
      Require(catalog.at("units").contains("m") &&
                  catalog.at("types").contains("Length") &&
                  !catalog.at("functions").get_array().empty(),
              "Catalog must contain units, aliases and function metadata");
      const auto declarations =
          Json::object("robot", Json::object("type", "Pose"));
      Require(Request(service, "expression/setDeclarations",
                      Json::object("variables", declarations))
                  .contains("result"),
              "Declarations must be accepted");
      catalog =
          Request(service, "expression/catalog", Json::object()).at("result");
      Require(catalog.at("variables").contains("robot") &&
                  !catalog.at("variables").contains("width"),
              "Catalog must reflect updated declarations");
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
               wpilib::expression::CatalogDimension{{"meters", 1}}}}});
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
      for (const auto& [source, representation] : std::array{
               std::pair{"Polygon(Rectangle(width, 2 m))", "polygon-rectangle"},
               std::pair{
                   "Polygon(Rectangle(Pose(0 m, 0 m), Translation(2 m, 1 m)))",
                   "rectangle-corners"}}) {
        const auto polygon =
            Request(service, "expression/analyzeGeometryHandles",
                    Json::object("expression", source));
        const auto& geometry = polygon.at("result");
        Require(
            geometry.at("type").get_string() == "Polygon" &&
                geometry.at("representation").get_string() == representation &&
                !geometry.at("canInsertVertex").get_bool(),
            "Rectangle polygon RPC must expose rectangle handles");
        const auto component =
            std::string_view{representation} == "polygon-rectangle"
                ? "size.y"
                : "corner.1.x";
        const auto polygon_edit = Request(
            service, "expression/editGeometryHandle",
            Json::object(
                "handleId", geometry.at("handleId").get_string(), "edits",
                Json::array(Json::object("id", component, "value", 3.0))));
        Require(polygon_edit.contains("result"),
                "Rectangle polygon handle edit failed");
      }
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
