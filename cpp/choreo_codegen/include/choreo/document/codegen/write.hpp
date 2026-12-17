// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "choreo/document/codegen/evaluated_document.hpp"

namespace choreo::document::codegen {

void WriteFiles(const std::filesystem::path& projectDirectory,
                const EvaluatedDocument& document,
                const std::vector<std::string>& obsoleteRoots);

}  // namespace choreo::document::codegen
