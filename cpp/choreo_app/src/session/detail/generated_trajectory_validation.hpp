// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/store.hpp"

namespace choreo::document::session::detail {

/**
 * Validates a generated trajectory against the provided document.
 *
 * Rejects incomplete results or results whose generation inputs no longer
 * match. Retains the current editable inputs and validates generated data
 * through a JSON round trip.
 *
 * @param document The document containing the definitions and constraints.
 * @param trajectory The trajectory to be validated.
 * @return The validated, round-tripped trajectory.
 */
Trajectory ValidateGeneratedTrajectory(const Document& document,
                                       Trajectory trajectory);

}  // namespace choreo::document::session::detail
