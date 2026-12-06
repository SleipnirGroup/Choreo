// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <string>

#include "choreo/expression/quantity.hpp"
#include "choreo/expression/syntax.hpp"

namespace choreo::expression {

const std::map<std::string, Dimension>& UnitRegistry();
const std::map<std::string, std::string>& QuantityFunctionAliases();
ParseOptions QuantityParseOptions();
void ConfigureQuantityBindings(chaiscript::ChaiScript& engine);
void ConfigureQuantityGlobals(chaiscript::ChaiScript& engine);

}  // namespace choreo::expression
