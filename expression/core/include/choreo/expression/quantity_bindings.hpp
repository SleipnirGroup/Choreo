// Copyright (c) Choreo contributors

#pragma once

#include <map>
#include <string>

#include "choreo/expression/quantity.hpp"
#include "choreo/expression/syntax.hpp"

namespace choreo::expression {

const std::map<std::string, units::precise_unit>& unit_registry();
ParseOptions quantity_parse_options();
void configure_quantity_bindings(chaiscript::ChaiScript& engine);
void configure_quantity_globals(chaiscript::ChaiScript& engine);

}  // namespace choreo::expression
