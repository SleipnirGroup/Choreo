// Copyright (c) Choreo contributors

#include <algorithm>
#include <set>
#include <string>

#include "choreo/document/store.hpp"

namespace choreo::document {

bool Document::CanGenerate(const std::string& trajectoryId) const {
  const auto* trajectory = trajectories.find(trajectoryId);
  if (!variablesValid || !configValid || !trajectory ||
      trajectory->params.waypoints.size() < 2) {
    return false;
  }
  std::set<std::string> objects{project.uuid, trajectoryId};
  for (const auto& waypoint : trajectory->params.waypoints) {
    objects.insert(waypoint.uuid);
  }
  for (const auto& constraint : trajectory->params.constraints) {
    if (constraint.enabled) {
      objects.insert(constraint.uuid);
    }
  }
  for (const auto& event : trajectory->events) {
    if (event.enabled) {
      objects.insert(event.uuid);
    }
  }
  return std::none_of(diagnostics.begin(), diagnostics.end(),
                      [&](const auto& diagnostic) {
                        return objects.contains(diagnostic.objectId);
                      });
}

}  // namespace choreo::document
