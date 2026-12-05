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

// One LSP session per transport connection. The host supplies declared symbols.
class LanguageServer {
 public:
  using CatalogProvider =
      std::function<completion::Catalog(std::string_view uri)>;
  using Sender = std::function<void(const wpi::util::json&)>;

  void Receive(std::string_view message, const CatalogProvider& catalog,
               const Sender& send);
  bool IsReady() const { return m_initialized && !m_shutdown; }

 private:
  struct Document {
    std::string text;
    int version;
    std::optional<completion::Type> expected;
    bool automaticCompletion = false;
  };
  void PublishDiagnostics(std::string_view uri, const Document& document,
                          const CatalogProvider& catalog,
                          const Sender& send) const;
  std::map<std::string, Document> m_documents;
  bool m_initialized = false;
  bool m_shutdown = false;
  bool m_snippets = false;
};

}  // namespace choreo::expression
