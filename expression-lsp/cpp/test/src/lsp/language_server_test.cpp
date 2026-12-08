// Copyright (c) Choreo contributors

#include "choreo/expression/language_server.hpp"

#include <algorithm>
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
constexpr std::string_view k_uri = "expression://context/editor";

class Fixture {
 public:
  Fixture() {
    catalog.types = {{"Length",
                      {"Quantity", choreo::expression::completion::Dimension{
                                       {"meter", 1}}}}};
    catalog.functions = {
        {"Pose", "Pose", {}, false},
        {"Pose", "Pose", {"Angle"}, false, {"heading"}},
        {"Pose", "Pose", {"Rotation"}, false, {"rotation"}},
        {"Pose", "Pose", {"Translation"}, false, {"translation"}},
        {"Pose", "Pose", {"Length", "Length"}, false, {"x", "y"}},
        {"Pose",
         "Pose",
         {"Translation", "Angle"},
         false,
         {"translation", "heading"}},
        {"Pose",
         "Pose",
         {"Translation", "Rotation"},
         false,
         {"translation", "rotation"}},
        {"Pose",
         "Pose",
         {"Length", "Length", "Angle"},
         false,
         {"x", "y", "heading"}},
        {"Pose",
         "Pose",
         {"Length", "Length", "Rotation"},
         false,
         {"x", "y", "rotation"}}};
    catalog.variables = {{"caf\xc3\xa9", {"Pose", {}}}};
  }

  void send(std::string_view method, Json params = Json::object(),
            bool request = true) {
    messages.clear();
    auto message = Json::object("jsonrpc", "2.0", "method", method, "params",
                                std::move(params));
    if (request) {
      message["id"] = 1;
    }
    server.receive(
        message.to_string(), [&](std::string_view) { return catalog; },
        [&](const Json& response) { messages.push_back(response); });
  }

  void initialize(bool snippet_support = true) {
    send("initialize",
         Json::object(
             "capabilities",
             Json::object(
                 "textDocument",
                 Json::object("completion",
                              Json::object("completionItem",
                                           Json::object("snippetSupport",
                                                        snippet_support))))));
    send("initialized", Json::object(), false);
  }

  void open(std::string_view text) {
    send("textDocument/didOpen",
         Json::object("textDocument",
                      Json::object("uri", k_uri, "languageId", "expression",
                                   "version", 1, "text", text)),
         false);
  }

  const Json& response() const {
    for (const auto& message : messages) {
      if (message.contains("id")) {
        return message;
      }
    }
    throw std::runtime_error("Missing JSON-RPC response");
  }

  choreo::expression::LanguageServer server;
  choreo::expression::completion::Catalog catalog;
  std::vector<Json> messages;
};

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

Json at(std::size_t character) {
  return Json::object("textDocument", Json::object("uri", k_uri), "position",
                      Json::object("line", 0, "character", character));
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
    Fixture fixture;
    if (test == "initialization") {
      fixture.send("initialize", Json::object("capabilities", Json::object()));
      const auto& capabilities =
          fixture.response().at("result").at("capabilities");
      require(
          capabilities.at("positionEncoding").get_string() == "utf-16" &&
              capabilities.at("textDocumentSync").at("change").get_number() ==
                  1,
          "LSP must advertise UTF-16 full document synchronization");
    } else if (test == "not-initialized") {
      fixture.send("textDocument/completion", at(0));
      require(fixture.response().at("error").at("code").get_number() == -32002,
              "Requests before initialize must receive ServerNotInitialized");
    } else {
      fixture.initialize(test != "plain-constructor-completion");
      if (test == "plain-constructor-completion") {
        fixture.open("Pos");
        fixture.send("textDocument/completion", at(3));
        const auto& item =
            fixture.response().at("result").at("items").get_array().front();
        require(item.at("textEdit").at("newText").get_string() ==
                    "Pose(0 m, 0 m, 0 rad)",
                "Clients without snippet support must receive plain valid "
                "constructor text");
      } else if (test == "completion-edits") {
        fixture.open("Pos");
        fixture.send("textDocument/completion", at(3));
        const auto& items =
            fixture.response().at("result").at("items").get_array();
        require(items.size() == 9 &&
                    items.front().at("label").get_string() ==
                        "Pose(x, y, heading)" &&
                    items.front().at("textEdit").at("newText").get_string() ==
                        "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0" &&
                    items.front()
                            .at("textEdit")
                            .at("range")
                            .at("end")
                            .at("character")
                            .get_number() == 3,
                "LSP completion must return a text edit and negotiated cursor "
                "snippet");
      } else if (test == "unicode-snippet") {
        fixture.open("ca");
        fixture.send("textDocument/completion", at(2));
        const auto& item =
            fixture.response().at("result").at("items").get_array().front();
        require(
            item.at("textEdit").at("newText").get_string() == "caf\xc3\xa9$0",
            "LSP snippet cursor insertion must use UTF-16 offsets without "
            "splitting UTF-8");
      } else if (test == "signature-ranges") {
        fixture.open("Pose(");
        fixture.send("textDocument/signatureHelp", at(5));
        const auto& help = fixture.response().at("result");
        const auto& signatures = help.at("signatures").get_array();
        const auto signature = std::find_if(
            signatures.begin(), signatures.end(), [](const auto& candidate) {
              return candidate.at("label").get_string() ==
                     "Pose(x: Length, y: Length) -> Pose";
            });
        require(signature != signatures.end() &&
                    signature->at("label").get_string() ==
                        "Pose(x: Length, y: Length) -> Pose" &&
                    signature->at("parameters")
                            .get_array()
                            .front()
                            .at("label")
                            .get_array()
                            .front()
                            .get_number() == 5 &&
                    help.at("activeParameter").get_number() == 0,
                "Signature help must supply parameter label ranges and the "
                "active argument");
      } else if (test == "document-version") {
        fixture.open("Pos");
        fixture.send("textDocument/didChange",
                     Json::object("textDocument",
                                  Json::object("uri", k_uri, "version", 1),
                                  "contentChanges",
                                  Json::array(Json::object("text", "Pose("))),
                     false);
        require(
            fixture.messages.size() == 1 &&
                fixture.messages.front().at("method").get_string() ==
                    "window/logMessage",
            "Stale document versions must be reported, not silently applied");
        fixture.send("textDocument/completion", at(3));
        require(
            fixture.response()
                    .at("result")
                    .at("items")
                    .get_array()
                    .front()
                    .at("textEdit")
                    .at("newText")
                    .get_string() == "Pose(${1:0 m}, ${2:0 m}, ${3:0 rad})$0",
            "A rejected stale change must leave the previous document text "
            "intact");
      } else if (test == "versioned-diagnostics") {
        fixture.open("Pose(");
        fixture.send("textDocument/didChange",
                     Json::object("textDocument",
                                  Json::object("uri", k_uri, "version", 2),
                                  "contentChanges",
                                  Json::array(Json::object("text", "Pose()"))),
                     false);
        const auto& params = fixture.messages.front().at("params");
        require(params.at("version").get_number() == 2 &&
                    params.at("diagnostics").get_array().empty(),
                "Fixing a draft must clear diagnostics with the synchronized "
                "document version");
      } else if (test == "automatic-completion") {
        fixture.open("Pose");
        fixture.send(
            "workspace/didChangeConfiguration",
            Json::object("settings", Json::object("uri", k_uri,
                                                  "automaticCompletion", true)),
            false);
        fixture.send("textDocument/completion", at(4));
        require(fixture.response().at("result").at("items").get_array().empty(),
                "Automatic assistance must not intercept an already complete "
                "token");
        fixture.send("workspace/didChangeConfiguration",
                     Json::object("settings",
                                  Json::object("uri", k_uri,
                                               "automaticCompletion", false)),
                     false);
        fixture.send("textDocument/completion", at(4));
        require(
            !fixture.response().at("result").at("items").get_array().empty(),
            "Explicit completion must offer the callable edit for a complete "
            "token");
      } else if (test == "completion-trigger-context") {
        fixture.open("Pose");
        auto params = at(4);
        params["context"] =
            Json::object("triggerKind", 2, "triggerCharacter", ".");
        fixture.send("textDocument/completion", params);
        require(fixture.response().at("result").at("items").get_array().empty(),
                "A standard trigger-character request must use automatic "
                "completion without custom settings");
        fixture.send(
            "workspace/didChangeConfiguration",
            Json::object("settings", Json::object("uri", k_uri,
                                                  "automaticCompletion", true)),
            false);
        params["context"] = Json::object("triggerKind", 1);
        fixture.send("textDocument/completion", params);
        require(
            !fixture.response().at("result").at("items").get_array().empty(),
            "An invoked completion request must override automatic settings");
      } else if (test == "completion-incomplete-trigger") {
        fixture.open("Pose");
        auto params = at(4);
        params["context"] = Json::object("triggerKind", 3);
        fixture.send("textDocument/completion", params);
        require(
            fixture.response().at("result").at("items").get_array().empty(),
            "Retriggering an incomplete list must use automatic completion");
      } else if (test == "completion-invalid-trigger") {
        fixture.open("Pose");
        auto params = at(4);
        params["context"] = Json::object("triggerKind", 0);
        fixture.send("textDocument/completion", params);
        require(
            fixture.response().at("error").at("code").get_number() == -32602,
            "Unsupported completion trigger kinds must be rejected");
      } else if (test == "invalid-configuration-preserves-context") {
        namespace completion = choreo::expression::completion;
        fixture.catalog.units = {
            {"rad", {"Quantity", completion::Dimension{{"radian", 1}}}},
            {"rpm",
             {"Quantity",
              completion::Dimension{{"radian", 1}, {"second", -1}}}}};
        fixture.open("1 r");
        fixture.send("workspace/didChangeConfiguration",
                     Json::object("settings",
                                  Json::object("uri", k_uri, "expectedType",
                                               "Quantity", "expectedDimension",
                                               Json::object("radian", 1))),
                     false);
        fixture.send("workspace/didChangeConfiguration",
                     Json::object("settings",
                                  Json::object("uri", k_uri, "expectedType",
                                               "Quantity", "expectedDimension",
                                               Json::object("radian", 0.5))),
                     false);
        require(fixture.messages.front().at("method").get_string() ==
                    "window/logMessage",
                "Invalid settings must be reported");
        fixture.send("textDocument/completion", at(3));
        const auto& items =
            fixture.response().at("result").at("items").get_array();
        require(items.size() == 1 &&
                    items.front().at("label").get_string() == "rad",
                "Invalid settings must not replace the previous expected "
                "dimension");
      } else if (test == "unknown-dimension") {
        fixture.open("1 m");
        fixture.send("workspace/didChangeConfiguration",
                     Json::object("settings",
                                  Json::object("uri", k_uri, "expectedType",
                                               "Quantity", "expectedDimension",
                                               Json::object("meters", 0))),
                     false);
        require(
            fixture.messages.front().at("method").get_string() ==
                "window/logMessage",
            "Unknown dimension names must be reported even for zero powers");
      } else if (test == "completion-sort-order") {
        fixture.catalog.variables.emplace(
            "apple", choreo::expression::completion::Type{"Other", {}});
        for (int index = 0; index < 12; ++index) {
          fixture.catalog.variables.emplace(
              "zebra" + std::to_string(index),
              choreo::expression::completion::Type{"Pose", {}});
        }
        fixture.open("");
        fixture.send(
            "workspace/didChangeConfiguration",
            Json::object("settings",
                         Json::object("uri", k_uri, "expectedType", "Pose")),
            false);
        fixture.send("textDocument/completion", at(0));
        const auto& items =
            fixture.response().at("result").at("items").get_array();
        require(items.size() > 10 &&
                    items.front().at("label").get_string() != "apple",
                "Compatible results must precede incompatible results");
        for (std::size_t index = 1; index < items.size(); ++index) {
          require(items[index - 1].at("sortText").get_string() <
                      items[index].at("sortText").get_string(),
                  "LSP sortText must preserve the full native ranking");
        }
      } else if (test == "variadic-signature") {
        fixture.catalog.functions.push_back({"Variadic", "Quantity", {}, true});
        fixture.open("Variadic(1, ");
        fixture.send("textDocument/signatureHelp", at(12));
        const auto& help = fixture.response().at("result");
        const auto& signature = help.at("signatures").get_array().front();
        require(
            signature.at("label").get_string() == "Variadic(...) -> Quantity" &&
                signature.at("parameters").get_array().size() == 1 &&
                help.at("activeParameter").get_number() == 0,
            "Variadic signature help must expose and select the variadic "
            "parameter without a leading comma");
      } else if (test == "close-document") {
        fixture.open("Pos");
        fixture.send("textDocument/didClose",
                     Json::object("textDocument", Json::object("uri", k_uri)),
                     false);
        fixture.send("textDocument/completion", at(3));
        require(
            fixture.response().at("error").at("code").get_number() == -32602,
            "Completion must reject a closed document");
      } else if (test == "unknown-method") {
        fixture.send("not/aMethod");
        require(
            fixture.response().at("error").at("code").get_number() == -32601,
            "Unsupported methods must return MethodNotFound");
      } else if (test == "ignored-notification") {
        fixture.send("$/setTrace", Json::object("value", "off"), false);
        require(fixture.messages.empty(),
                "Unsupported $/ notifications must be ignored");
      } else if (test == "invalid-request") {
        fixture.messages.clear();
        fixture.server.receive("[]", {}, [&](const Json& response) {
          fixture.messages.push_back(response);
        });
        require(fixture.response().at("id").is_null() &&
                    fixture.response().at("error").at("code").get_number() ==
                        -32600,
                "Invalid JSON-RPC messages must receive an error response with "
                "a null id");
      } else if (test == "shutdown") {
        fixture.send("shutdown", nullptr);
        require(fixture.response().at("result").is_null(),
                "Shutdown should return null");
        fixture.send("textDocument/completion", at(0));
        require(fixture.response().contains("error"),
                "Requests after shutdown must be rejected");
      } else {
        throw std::invalid_argument("Unknown language-server test");
      }
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
