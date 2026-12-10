// Copyright (c) Choreo contributors

#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include <choreo/expression/completion/completion.hpp>
#include <wpi/util/json.hpp>

namespace choreo::expression {

/// One LSP session per transport connection. The host supplies declared
/// symbols.
class LanguageServer {
 public:
  /// Supplies the completion catalog for a document URI.
  using CatalogProvider =
      std::function<completion::Catalog(std::string_view uri)>;
  /// Sends one JSON-RPC response or notification.
  using Sender = std::function<void(const wpi::util::json&)>;

  /// Processes one JSON-RPC message, sending responses through the callback.
  void receive(std::string_view message, const CatalogProvider& catalog,
               const Sender& send);
  /// Returns whether the session is initialized and has not shut down.
  bool is_ready() const { return m_initialized && !m_shutdown; }

 private:
  struct Document {
    std::string text;
    int version;
    std::optional<completion::Type> expected;
    bool automatic_completion = false;
  };
  void publish_diagnostics(std::string_view uri, const Document& document,
                           const CatalogProvider& catalog,
                           const Sender& send) const;
  std::map<std::string, Document> m_documents;
  bool m_initialized = false;
  bool m_shutdown = false;
  bool m_snippets = false;
};

}  // namespace choreo::expression
