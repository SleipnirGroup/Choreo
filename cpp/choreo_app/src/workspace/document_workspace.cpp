// Copyright (c) Choreo contributors

#include "choreo/document/document_workspace.hpp"

#include <utility>

namespace choreo::document::workspace {

void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized) {
  auto prepared =
      session.PrepareReload(persistence::DeserializeDocument(serialized));
  state.ResetSaved(serialized);
  session.Reload(std::move(prepared));
}

void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files) {
  Reload(session, state, persistence::ReadDocumentFiles(files));
}

}  // namespace choreo::document::workspace
