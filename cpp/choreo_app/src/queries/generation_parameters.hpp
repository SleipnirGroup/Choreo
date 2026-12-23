// Copyright (c) Choreo contributors

#pragma once

#include <string>

#include "choreo/document/parameters.hpp"

namespace choreo::document {
class Document;
}

namespace choreo::document::queries::detail {

bool SameGenerationParameters(const Parameters& a, const Parameters& b);
bool CanAcceptGeneratedMotion(const Document& document,
                              const std::string& trajectoryId);

}  // namespace choreo::document::queries::detail
