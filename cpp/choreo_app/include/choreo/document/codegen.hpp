// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "choreo/document/store.hpp"

namespace choreo::document::codegen {

void WriteFiles(const std::filesystem::path& projectDirectory,
                const Document& document,
                const std::vector<std::string>& obsoleteRoots);

}  // namespace choreo::document::codegen
