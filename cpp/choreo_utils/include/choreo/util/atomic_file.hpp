// Copyright (c) Choreo contributors

#pragma once

#include <filesystem>
#include <string>

namespace choreo::util {

// When replace is false, fail if the destination already exists.
void WriteFileAtomically(const std::filesystem::path& path,
                         const std::string& content, bool replace = true);

}  // namespace choreo::util
