// Copyright (c) Choreo contributors

#pragma once

#include "choreo/document/store.hpp"

namespace choreo::document::detail {

/**
 * Validates a generated trajectory against the provided document.
 *
 * Rejects incomplete or stale generation results and changes to editable
 * inputs. The result is validated through a JSON round trip.
 *
 * @param document The document containing the definitions and constraints.
 * @param trajectory The trajectory to be validated.
 * @return The validated, round-tripped trajectory.
 */
Trajectory ValidateGeneratedTrajectory(const Document& document,
                                       Trajectory trajectory);

}  // namespace choreo::document::detail
