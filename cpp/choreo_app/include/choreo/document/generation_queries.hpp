// Copyright (c) Choreo contributors

#pragma once

#include <string>

#include "choreo/document/store.hpp"

namespace choreo::document::queries {

bool CanGenerate(const Document& document, const std::string& trajectoryId);
bool AreTrajectoryParametersDirty(const Document& document,
                                  const std::string& trajectoryId);
bool IsTrajectoryConfigDirty(const Document& document,
                             const std::string& trajectoryId);
bool AreTrajectoryGenerationInputsDirty(const Document& document,
                                        const std::string& trajectoryId);

}  // namespace choreo::document::queries
