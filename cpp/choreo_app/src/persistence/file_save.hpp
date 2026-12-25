// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/document_persistence.hpp"

namespace choreo::document::persistence::detail {

// Replace a file, require an existing file, or create without replacement.
enum class FileSaveMode { replace, require_existing, exclusive_create };

// Validate paths, the project's variables path, trajectory IDs, and the save
// set.
void ValidateSerializedSet(const DocumentFiles& files,
                           const SerializedDocument& serialized,
                           const SaveSet& saveSet);
// Save according to the mode; non-exclusive saves skip unchanged regular files
// with one link.
void SaveFile(const std::filesystem::path& path, const std::string& content,
              FileSaveMode mode);

}  // namespace choreo::document::persistence::detail
