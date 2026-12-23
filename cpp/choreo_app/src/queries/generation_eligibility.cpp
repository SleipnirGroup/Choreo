// Copyright (c) Choreo contributors

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "choreo/document/evaluation.hpp"
#include "choreo/document/generation_queries.hpp"
#include "generation_parameters.hpp"

namespace choreo::document::queries {
namespace {

bool SameValue(const wpi::math::Rotation2d& a, const wpi::math::Rotation2d& b) {
  return a.Radians().value() == b.Radians().value();
}

bool SameValue(const wpi::math::Translation2d& a,
               const wpi::math::Translation2d& b) {
  return a.X().value() == b.X().value() && a.Y().value() == b.Y().value();
}

bool SameValue(const wpi::math::Pose2d& a, const wpi::math::Pose2d& b) {
  return SameValue(a.Translation(), b.Translation()) &&
         SameValue(a.Rotation(), b.Rotation());
}

template <typename Value>
bool SameValue(const Value& a, const Value& b) {
  return a.value() == b.value();
}

template <typename Value>
bool SameExpression(const Expression<Value>& a, const Expression<Value>& b) {
  return a.value && b.value && SameValue(*a.value, *b.value);
}

std::optional<std::size_t> WaypointIndex(const WaypointId& id,
                                         const std::vector<Waypoint>& points) {
  if (points.empty()) {
    return std::nullopt;
  }
  if (const auto* boundary = std::get_if<WaypointBoundary>(&id)) {
    return *boundary == WaypointBoundary::First ? 0 : points.size() - 1;
  }
  const auto& uuid = std::get<std::string>(id);
  const auto found =
      std::find_if(points.begin(), points.end(),
                   [&](const auto& p) { return p.uuid == uuid; });
  if (found == points.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(found - points.begin());
}

bool SameScope(const constraints::Constraint& a,
               const constraints::Constraint& b,
               const std::vector<Waypoint>& points) {
  auto aFrom = WaypointIndex(a.from, points);
  auto bFrom = WaypointIndex(b.from, points);
  if (!aFrom || !bFrom || a.to.has_value() != b.to.has_value()) {
    return false;
  }
  if (!a.to) {
    return aFrom == bFrom;
  }
  auto aTo = WaypointIndex(*a.to, points);
  auto bTo = WaypointIndex(*b.to, points);
  if (!aTo || !bTo) {
    return false;
  }
  if (*aFrom > *aTo) {
    std::swap(aFrom, aTo);
  }
  if (*bFrom > *bTo) {
    std::swap(bFrom, bTo);
  }
  return aFrom == bFrom && aTo == bTo;
}

bool SameConstraint(const constraints::Constraint& a,
                    const constraints::Constraint& b,
                    const std::vector<Waypoint>& points) {
  if (a.data.index() != b.data.index() || !SameScope(a, b, points)) {
    return false;
  }
  return std::visit(
      [&](const auto& left) {
        using T = std::decay_t<decltype(left)>;
        const auto& right = std::get<T>(b.data);
        if constexpr (std::is_same_v<T, constraints::StopPoint>) {
          return true;
        } else if constexpr (std::is_same_v<T,
                                            constraints::HeadingConstraint>) {
          return SameExpression(left.heading, right.heading) &&
                 SameExpression(left.tolerance, right.tolerance);
        } else if constexpr (std::is_same_v<T, constraints::PointAt>) {
          return SameExpression(left.target, right.target) &&
                 SameExpression(left.tolerance, right.tolerance) &&
                 SameExpression(left.heading, right.heading);
        } else {
          return SameExpression(left.max, right.max);
        }
      },
      a.data);
}

}  // namespace

bool detail::SameGenerationParameters(const Parameters& a,
                                      const Parameters& b) {
  if (a.waypoints.size() != b.waypoints.size()) {
    return false;
  }
  bool automaticIntervals = false;
  for (std::size_t i = 0; i < a.waypoints.size(); ++i) {
    const auto& left = a.waypoints[i];
    const auto& right = b.waypoints[i];
    const bool outgoing = i + 1 < a.waypoints.size();
    if (left.uuid != right.uuid || !SameExpression(left.pose, right.pose) ||
        left.fixTranslation != right.fixTranslation ||
        left.fixHeading != right.fixHeading ||
        (i > 0 && outgoing && left.split != right.split)) {
      return false;
    }
    if (outgoing) {
      if (left.overrideIntervals != right.overrideIntervals ||
          (left.overrideIntervals && left.intervals != right.intervals)) {
        return false;
      }
      automaticIntervals |= !left.overrideIntervals;
    }
  }
  if (automaticIntervals && !SameExpression(a.targetDt, b.targetDt)) {
    return false;
  }
  auto left = a.constraints.begin();
  auto right = b.constraints.begin();
  while (true) {
    left = std::find_if(left, a.constraints.end(),
                        [](const auto& c) { return c.enabled; });
    right = std::find_if(right, b.constraints.end(),
                         [](const auto& c) { return c.enabled; });
    if (left == a.constraints.end() || right == b.constraints.end()) {
      return left == a.constraints.end() && right == b.constraints.end();
    }
    if (!SameConstraint(*left, *right, a.waypoints)) {
      return false;
    }
    ++left;
    ++right;
  }
}

bool AreTrajectoryParametersDirty(const Document& document,
                                  const std::string& trajectoryId) {
  const auto* trajectory = document.trajectories.find(trajectoryId);
  if (!trajectory) {
    throw std::invalid_argument("trajectory not found: " + trajectoryId);
  }
  if (!trajectory->snapshot) {
    return true;
  }
  const auto parameters =
      evaluation::MaterializeParameters(document, trajectoryId);
  return !detail::SameGenerationParameters(parameters, *trajectory->snapshot);
}

bool IsTrajectoryConfigDirty(const Document& document,
                             const std::string& trajectoryId) {
  const auto* trajectory = document.trajectories.find(trajectoryId);
  if (!trajectory) {
    throw std::invalid_argument("trajectory not found: " + trajectoryId);
  }
  const auto config = evaluation::MaterializeProject(document).config;
  return !document.evaluation.variablesValid ||
         !document.evaluation.configValid || !config || !trajectory->config ||
         *config != *trajectory->config;
}

bool AreTrajectoryGenerationInputsDirty(const Document& document,
                                        const std::string& trajectoryId) {
  return IsTrajectoryConfigDirty(document, trajectoryId) ||
         AreTrajectoryParametersDirty(document, trajectoryId) ||
         !CanGenerate(document, trajectoryId);
}

namespace {

bool InputsAllowGeneration(const Document& document,
                           const std::string& trajectoryId, bool checkEvents) {
  const auto* trajectory = document.trajectories.find(trajectoryId);
  if (!document.evaluation.variablesValid || !document.evaluation.configValid ||
      !trajectory || trajectory->params.waypoints.size() < 2) {
    return false;
  }
  std::set<std::string> objects{document.project.uuid, trajectoryId};
  for (const auto& waypoint : trajectory->params.waypoints) {
    objects.insert(waypoint.uuid);
  }
  for (const auto& constraint : trajectory->params.constraints) {
    if (constraint.enabled) {
      objects.insert(constraint.uuid);
    }
  }
  if (checkEvents) {
    for (const auto& event : trajectory->events) {
      if (event.enabled) {
        objects.insert(event.uuid);
      }
    }
  }
  return std::none_of(document.evaluation.diagnostics.begin(),
                      document.evaluation.diagnostics.end(),
                      [&](const auto& diagnostic) {
                        return objects.contains(diagnostic.objectId);
                      });
}

}  // namespace

bool detail::CanAcceptGeneratedMotion(const Document& document,
                                      const std::string& trajectoryId) {
  return InputsAllowGeneration(document, trajectoryId, false);
}

bool CanGenerate(const Document& document, const std::string& trajectoryId) {
  return InputsAllowGeneration(document, trajectoryId, true);
}

}  // namespace choreo::document::queries
