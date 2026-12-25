// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/document_persistence.hpp"

namespace choreo::document::persistence::detail {

enum class FileSaveMode { replace, require_existing, exclusive_create };

void ValidateSerializedSet(const DocumentFiles& files,
                           const SerializedDocument& serialized,
                           const SaveSet& saveSet);
void SaveFile(const std::filesystem::path& path, const std::string& content,
              FileSaveMode mode);

}  // namespace choreo::document::persistence::detail
