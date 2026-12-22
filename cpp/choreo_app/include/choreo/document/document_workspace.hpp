// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"

namespace choreo::document::workspace {

void Reload(session::DocumentStore& session,
            persistence::DocumentPersistence& state,
            const persistence::SerializedDocument& serialized);
void ReloadFiles(session::DocumentStore& session,
                 persistence::DocumentPersistence& state,
                 const persistence::DocumentFiles& files);

}  // namespace choreo::document::workspace
