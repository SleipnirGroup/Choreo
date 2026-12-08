// Copyright (c) Choreo contributors

#include "choreo/expression/language_server.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace choreo::expression {
namespace {

using Json = wpi::util::json;

std::size_t length(std::string_view source) {
  std::size_t result = 0;
  for (const unsigned char character : source) {
    if ((character & 0xc0) != 0x80) {
      result += character >= 0xf0 ? 2 : 1;
    }
  }
  return result;
}

std::size_t natural(const Json& value) {
  if (!value.is_number() || !std::isfinite(value.get_number()) ||
      value.get_number() < 0 ||
      std::floor(value.get_number()) != value.get_number() ||
      value.get_number() > 2147483647) {
    throw std::invalid_argument("Expected a non-negative LSP integer");
  }
  return static_cast<std::size_t>(value.get_number());
}

Json position(std::string_view source, std::size_t offset) {
  std::size_t line = 0;
  std::size_t character = 0;
  for (const unsigned char byte : source) {
    if (offset == 0) {
      break;
    }
    if ((byte & 0xc0) == 0x80) {
      continue;
    }
    const auto width = byte >= 0xf0 ? 2u : 1u;
    offset -= width;
    if (byte == '\n') {
      ++line;
      character = 0;
    } else {
      character += width;
    }
  }
  return Json::object("line", line, "character", character);
}

std::size_t offset(std::string_view source, const Json& position) {
  const auto line = natural(position.at("line"));
  const auto character = natural(position.at("character"));
  std::size_t start = 0;
  for (std::size_t index = 0; index < line; ++index) {
    const auto next = source.find('\n', start);
    if (next == std::string_view::npos) {
      throw std::invalid_argument("LSP line is outside the document");
    }
    start = next + 1;
  }
  auto end = source.find('\n', start);
  if (end == std::string_view::npos) {
    end = source.size();
  }
  if (end > start && source[end - 1] == '\r') {
    --end;
  }
  if (character > length(source.substr(start, end - start))) {
    throw std::invalid_argument("LSP character is outside the line");
  }
  return length(source.substr(0, start)) + character;
}

Json range(std::string_view source, std::size_t start, std::size_t end) {
  return Json::object("start", position(source, start), "end",
                      position(source, end));
}

int item_kind(std::string_view kind) {
  if (kind == "Method") {
    return 2;
  }
  if (kind == "Function") {
    return 3;
  }
  if (kind == "Constructor") {
    return 4;
  }
  if (kind == "Variable") {
    return 6;
  }
  return 11;
}

std::string join(const std::vector<std::string>& signatures) {
  std::string result;
  for (const auto& signature : signatures) {
    result += (result.empty() ? "" : "\n") + signature;
  }
  return result;
}

std::string snippet(const completion::Edit& edit) {
  if (edit.cursor < edit.start) {
    throw std::logic_error("Completion cursor precedes the replacement");
  }
  auto remaining = edit.cursor - edit.start;
  std::string result;
  bool inserted = false;
  for (const unsigned char character : edit.text) {
    if ((character & 0xc0) != 0x80 && !inserted) {
      if (remaining == 0) {
        result += "$0";
        inserted = true;
      } else {
        const auto width = character >= 0xf0 ? 2u : 1u;
        if (remaining < width) {
          throw std::logic_error("Completion cursor splits a surrogate pair");
        }
        remaining -= width;
      }
    }
    if (character == '\\' || character == '$' || character == '}') {
      result += '\\';
    }
    result += static_cast<char>(character);
  }
  if (!inserted) {
    if (remaining != 0) {
      throw std::logic_error("Completion cursor is outside the replacement");
    }
    result += "$0";
  }
  return result;
}

}  // namespace

void LanguageServer::publish_diagnostics(std::string_view uri,
                                         const Document& document,
                                         const CatalogProvider& catalog,
                                         const Sender& send) const {
  const auto completed = completion::complete_expression(
      {document.text, 0, false, document.expected}, catalog(uri));
  Json diagnostics = Json::array();
  const auto diagnostic = completed.argument_diagnostic
                              ? completed.argument_diagnostic
                              : completed.syntax_diagnostic;
  if (diagnostic) {
    diagnostics.get_array().push_back(Json::object(
        "range", range(document.text, 0, length(document.text)), "severity", 1,
        "source", "expression", "message", *diagnostic));
  }
  send(Json::object("jsonrpc", "2.0", "method",
                    "textDocument/publishDiagnostics", "params",
                    Json::object("uri", uri, "version", document.version,
                                 "diagnostics", std::move(diagnostics))));
}

void LanguageServer::receive(std::string_view message,
                             const CatalogProvider& catalog,
                             const Sender& send) {
  Json request;
  try {
    request = Json::parse_or_throw(message);
  } catch (const std::exception& error) {
    send(Json::object("jsonrpc", "2.0", "id", nullptr, "error",
                      Json::object("code", -32700, "message", error.what())));
    return;
  }
  const bool has_id = request.is_object() && request.contains("id");
  const auto fail = [&](int code, std::string_view explanation) {
    if (has_id) {
      send(Json::object("jsonrpc", "2.0", "id", request.at("id"), "error",
                        Json::object("code", code, "message", explanation)));
    } else {
      send(Json::object("jsonrpc", "2.0", "method", "window/logMessage",
                        "params",
                        Json::object("type", 1, "message", explanation)));
    }
  };
  try {
    if (!request.is_object() || !request.contains("jsonrpc") ||
        !request.at("jsonrpc").is_string() ||
        request.at("jsonrpc").get_string() != "2.0" ||
        !request.contains("method") || !request.at("method").is_string() ||
        (has_id && !request.at("id").is_string() &&
         !request.at("id").is_number() && !request.at("id").is_null())) {
      send(Json::object(
          "jsonrpc", "2.0", "id", nullptr, "error",
          Json::object("code", -32600, "message", "Invalid JSON-RPC request")));
      return;
    }
    const auto method = request.at("method").get_string();
    const auto reply = [&](Json result) {
      if (has_id) {
        send(Json::object("jsonrpc", "2.0", "id", request.at("id"), "result",
                          std::move(result)));
      }
    };
    if (method == "exit") {
      m_documents.clear();
      m_shutdown = true;
      return;
    }
    if (method == "initialize") {
      if (m_initialized || m_shutdown) {
        fail(-32600, "Language server is already initialized or shut down");
        return;
      }
      const auto& params = request.at("params");
      if (params.contains("capabilities")) {
        const auto& capabilities = params.at("capabilities");
        if (capabilities.contains("textDocument") &&
            capabilities.at("textDocument").contains("completion")) {
          const auto& completion =
              capabilities.at("textDocument").at("completion");
          m_snippets =
              completion.contains("completionItem") &&
              completion.at("completionItem").contains("snippetSupport") &&
              completion.at("completionItem").at("snippetSupport").get_bool();
        }
      }
      m_initialized = true;
      reply(Json::object(
          "capabilities",
          Json::object("positionEncoding", "utf-16", "textDocumentSync",
                       Json::object("openClose", true, "change", 1),
                       "completionProvider",
                       Json::object("triggerCharacters", Json::array(".", "_")),
                       "signatureHelpProvider",
                       Json::object("triggerCharacters", Json::array("(", ","),
                                    "retriggerCharacters", Json::array(")"))),
          "serverInfo", Json::object("name", "expression-language-server")));
      return;
    }
    if (!m_initialized) {
      fail(-32002, "Language server is not initialized");
      return;
    }
    if (m_shutdown) {
      fail(-32600, "Language server is shut down");
      return;
    }
    if (method == "initialized" || (!has_id && method.starts_with("$/"))) {
      return;
    }
    if (method == "shutdown") {
      m_shutdown = true;
      reply(nullptr);
      return;
    }
    if (method != "workspace/didChangeConfiguration" &&
        method != "textDocument/didOpen" && method != "textDocument/didClose" &&
        method != "textDocument/didChange" &&
        method != "textDocument/completion" &&
        method != "textDocument/signatureHelp") {
      fail(-32601, "Method not found");
      return;
    }
    const auto& params = request.at("params");
    if (method == "workspace/didChangeConfiguration") {
      const auto& settings = params.at("settings");
      const auto uri = settings.at("uri").get_string();
      auto& document = m_documents.at(uri);
      const auto automatic_completion =
          settings.contains("automaticCompletion") &&
          settings.at("automaticCompletion").get_bool();
      std::optional<completion::Type> expected;
      if (settings.contains("expectedType")) {
        expected =
            completion::Type{settings.at("expectedType").get_string(), {}};
        if (settings.contains("expectedDimension")) {
          completion::Dimension dimension;
          for (const auto& [name, exponent] :
               settings.at("expectedDimension").get_object()) {
            if (!completion::is_dimension_base_unit(name) ||
                !exponent.is_number() ||
                !std::isfinite(exponent.get_number()) ||
                std::abs(exponent.get_number()) > 16 ||
                std::floor(exponent.get_number()) != exponent.get_number()) {
              throw std::invalid_argument(
                  "Invalid expected dimension exponent");
            }
            if (exponent.get_number() != 0) {
              dimension[name] = static_cast<int>(exponent.get_number());
            }
          }
          expected->dimension = std::move(dimension);
        }
      }
      document.automatic_completion = automatic_completion;
      document.expected = std::move(expected);
      publish_diagnostics(uri, document, catalog, send);
      return;
    }
    const auto& identifier = params.at("textDocument");
    const auto uri = identifier.at("uri").get_string();
    if (method == "textDocument/didOpen") {
      if (m_documents.contains(uri)) {
        throw std::invalid_argument("Document is already open");
      }
      Document document{identifier.at("text").get_string(),
                        static_cast<int>(natural(identifier.at("version"))),
                        {}};
      catalog(uri);
      m_documents.emplace(uri, std::move(document));
      publish_diagnostics(uri, m_documents.at(uri), catalog, send);
      return;
    }
    if (method == "textDocument/didClose") {
      if (m_documents.erase(uri) == 0) {
        throw std::invalid_argument("Document is not open");
      }
      send(Json::object(
          "jsonrpc", "2.0", "method", "textDocument/publishDiagnostics",
          "params", Json::object("uri", uri, "diagnostics", Json::array())));
      return;
    }
    auto& document = m_documents.at(uri);
    if (method == "textDocument/didChange") {
      const auto version = static_cast<int>(natural(identifier.at("version")));
      if (version <= document.version) {
        throw std::invalid_argument("Document versions must increase");
      }
      const auto& changes = params.at("contentChanges").get_array();
      if (changes.size() != 1 || changes.front().contains("range")) {
        throw std::invalid_argument(
            "Full document synchronization is required");
      }
      document.text = changes.front().at("text").get_string();
      document.version = version;
      publish_diagnostics(uri, document, catalog, send);
      return;
    }
    if (method != "textDocument/completion" &&
        method != "textDocument/signatureHelp") {
      fail(-32601, "Method not found");
      return;
    }
    const auto cursor = offset(document.text, params.at("position"));
    bool manual = !document.automatic_completion;
    if (method == "textDocument/completion" && params.contains("context")) {
      const auto trigger = natural(params.at("context").at("triggerKind"));
      if (trigger < 1 || trigger > 3) {
        throw std::invalid_argument("Invalid completion trigger kind");
      }
      manual = trigger == 1;
    }
    const auto completed = completion::complete_expression(
        {document.text, cursor, manual, document.expected}, catalog(uri));
    if (method == "textDocument/signatureHelp") {
      Json signatures = Json::array();
      auto active_parameter = completed.active_parameter.value_or(0);
      for (const auto& signature : completed.signatures) {
        std::string label = signature.name + "(";
        Json parameters = Json::array();
        for (std::size_t index = 0; index < signature.parameter_types.size();
             ++index) {
          if (parameters.get_array().size() > 0) {
            label += ", ";
          }
          const auto start = length(label);
          if (signature.parameter_names.size() ==
              signature.parameter_types.size()) {
            label += signature.parameter_names[index] + ": ";
          }
          label += signature.parameter_types[index];
          parameters.get_array().push_back(
              Json::object("label", Json::array(start, length(label))));
        }
        if (signature.variadic) {
          if (!parameters.get_array().empty()) {
            label += ", ";
          }
          const auto start = length(label);
          label += "...";
          parameters.get_array().push_back(
              Json::object("label", Json::array(start, length(label))));
        }
        if (signatures.get_array().empty() && !parameters.get_array().empty()) {
          active_parameter =
              std::min(active_parameter, parameters.get_array().size() - 1);
        }
        label += ") -> " + signature.return_type;
        signatures.get_array().push_back(
            Json::object("label", label, "parameters", std::move(parameters)));
      }
      if (signatures.get_array().empty()) {
        reply(nullptr);
      } else {
        reply(Json::object("signatures", std::move(signatures),
                           "activeSignature", 0, "activeParameter",
                           active_parameter));
      }
      return;
    }
    Json items = Json::array();
    const auto rank_width = std::to_string(completed.items.size()).size();
    for (std::size_t index = 0; index < completed.items.size(); ++index) {
      const auto& item = completed.items[index];
      const auto rank = std::to_string(index);
      auto text = item.edit.text;
      if (m_snippets) {
        text = item.edit.snippet_text ? *item.edit.snippet_text
                                      : snippet(item.edit);
      }
      items.get_array().push_back(Json::object(
          "label", item.label, "kind", item_kind(item.kind), "detail",
          item.detail, "documentation",
          Json::object("kind", "plaintext", "value", join(item.signatures)),
          "sortText", std::string(rank_width - rank.size(), '0') + rank,
          "insertTextFormat", m_snippets ? 2 : 1, "textEdit",
          Json::object("range",
                       range(document.text, item.edit.start, item.edit.end),
                       "newText", text),
          "data", Json::object("version", document.version)));
    }
    reply(Json::object("isIncomplete", false, "items", std::move(items)));
  } catch (const std::logic_error& error) {
    fail(-32602, error.what());
  }
}

}  // namespace choreo::expression
