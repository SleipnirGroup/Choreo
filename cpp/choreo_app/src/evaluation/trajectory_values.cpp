// Copyright (c) Choreo contributors

#include "trajectory_values.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace choreo::document::evaluation::detail {

TrajectoryValues::TrajectoryValues(const Trajectory& trajectory,
                                   const TrajectoryValues* previous)
    : targetDt_{trajectory.params.targetDt.value} {
  const bool reuseIdentities = previous && previous->Matches(trajectory);
  auto identities = reuseIdentities ? nullptr : std::make_shared<Identities>();
  waypoints_.reserve(trajectory.params.waypoints.size());
  for (const auto& waypoint : trajectory.params.waypoints) {
    if (identities) {
      identities->waypoints.push_back(waypoint.uuid);
    }
    waypoints_.push_back(waypoint.pose.value);
  }
  constraints_.reserve(trajectory.params.constraints.size());
  for (const auto& constraint : trajectory.params.constraints) {
    if (identities) {
      identities->constraints.push_back(constraint.uuid);
      identities->constraintTypes.push_back(constraint.data.index());
    }
    constraints_.push_back(CaptureConstraint(constraint.data));
  }
  eventOffsets_.reserve(trajectory.events.size());
  for (const auto& event : trajectory.events) {
    if (identities) {
      identities->events.push_back(event.uuid);
    }
    eventOffsets_.push_back(event.from.offset.value);
  }
  if (reuseIdentities) {
    identities_ = previous->identities_;
  } else {
    identities_ = std::move(identities);
  }
}

bool TrajectoryValues::Matches(const Trajectory& trajectory) const {
  if (identities_->waypoints.size() != trajectory.params.waypoints.size() ||
      identities_->constraints.size() != trajectory.params.constraints.size() ||
      identities_->events.size() != trajectory.events.size()) {
    return false;
  }
  for (std::size_t i = 0; i < identities_->waypoints.size(); ++i) {
    if (identities_->waypoints[i] != trajectory.params.waypoints[i].uuid) {
      return false;
    }
  }
  for (std::size_t i = 0; i < identities_->constraints.size(); ++i) {
    if (identities_->constraints[i] != trajectory.params.constraints[i].uuid ||
        identities_->constraintTypes[i] !=
            trajectory.params.constraints[i].data.index()) {
      return false;
    }
  }
  for (std::size_t i = 0; i < identities_->events.size(); ++i) {
    if (identities_->events[i] != trajectory.events[i].uuid) {
      return false;
    }
  }
  return true;
}

void TrajectoryValues::Restore(Trajectory& trajectory) const {
  if (waypoints_.size() != trajectory.params.waypoints.size() ||
      constraints_.size() != trajectory.params.constraints.size() ||
      eventOffsets_.size() != trajectory.events.size()) {
    throw std::logic_error("evaluation trajectory structure changed");
  }
  trajectory.params.targetDt.value = targetDt_;
  for (std::size_t i = 0; i < waypoints_.size(); ++i) {
    trajectory.params.waypoints[i].pose.value = waypoints_[i];
  }
  for (std::size_t i = 0; i < constraints_.size(); ++i) {
    RestoreConstraint(constraints_[i], trajectory.params.constraints[i].data);
  }
  for (std::size_t i = 0; i < eventOffsets_.size(); ++i) {
    trajectory.events[i].from.offset.value = eventOffsets_[i];
  }
}

void TrajectoryValues::RestoreMatching(Trajectory& target,
                                       bool includeTargetDt) const {
  if (includeTargetDt && Matches(target)) {
    Restore(target);
    return;
  }
  if (includeTargetDt) {
    target.params.targetDt.value = targetDt_;
  }
  std::unordered_map<std::string, std::size_t> indices;
  for (std::size_t i = 0; i < identities_->waypoints.size(); ++i) {
    indices.emplace(identities_->waypoints[i], i);
  }
  for (auto& waypoint : target.params.waypoints) {
    if (const auto found = indices.find(waypoint.uuid);
        found != indices.end()) {
      waypoint.pose.value = waypoints_[found->second];
    }
  }
  indices.clear();
  for (std::size_t i = 0; i < identities_->constraints.size(); ++i) {
    indices.emplace(identities_->constraints[i], i);
  }
  for (auto& constraint : target.params.constraints) {
    if (const auto found = indices.find(constraint.uuid);
        found != indices.end() && identities_->constraintTypes[found->second] ==
                                      constraint.data.index()) {
      RestoreConstraint(constraints_[found->second], constraint.data);
    }
  }
  indices.clear();
  for (std::size_t i = 0; i < identities_->events.size(); ++i) {
    indices.emplace(identities_->events[i], i);
  }
  for (auto& event : target.events) {
    if (const auto found = indices.find(event.uuid); found != indices.end()) {
      event.from.offset.value = eventOffsets_[found->second];
    }
  }
}

bool TrajectoryValues::Clear(Trajectory& trajectory) {
  bool changed = false;
  const auto clear = [&](auto& value) {
    changed |= value.has_value();
    value.reset();
  };
  clear(trajectory.params.targetDt.value);
  for (auto& waypoint : trajectory.params.waypoints) {
    clear(waypoint.pose.value);
  }
  for (auto& constraint : trajectory.params.constraints) {
    std::visit(
        [&](auto& data) {
          using T = std::decay_t<decltype(data)>;
          if constexpr (std::is_same_v<T, constraints::MaxLinearVelocity> ||
                        std::is_same_v<T, constraints::MaxLinearAcceleration> ||
                        std::is_same_v<T, constraints::MaxAngularVelocity>) {
            clear(data.max.value);
          } else if constexpr (std::is_same_v<T,
                                              constraints::HeadingConstraint>) {
            clear(data.heading.value);
            clear(data.tolerance.value);
          } else if constexpr (std::is_same_v<T, constraints::PointAt>) {
            clear(data.target.value);
            clear(data.tolerance.value);
            clear(data.heading.value);
          } else {
            static_assert(std::is_same_v<T, constraints::StopPoint>);
          }
        },
        constraint.data);
  }
  for (auto& event : trajectory.events) {
    clear(event.from.offset.value);
  }
  return changed;
}

TrajectoryValues::ConstraintValues TrajectoryValues::CaptureConstraint(
    const constraints::ConstraintData& data) {
  return std::visit(
      [](const auto& constraint) -> ConstraintValues {
        using T = std::decay_t<decltype(constraint)>;
        if constexpr (std::is_same_v<T, constraints::MaxLinearVelocity>) {
          return LinearVelocity{constraint.max.value};
        } else if constexpr (std::is_same_v<T,
                                            constraints::MaxAngularVelocity>) {
          return AngularVelocity{constraint.max.value};
        } else if constexpr (std::is_same_v<T,
                                            constraints::HeadingConstraint>) {
          return Heading{constraint.heading.value, constraint.tolerance.value};
        } else if constexpr (std::is_same_v<
                                 T, constraints::MaxLinearAcceleration>) {
          return LinearAcceleration{constraint.max.value};
        } else if constexpr (std::is_same_v<T, constraints::StopPoint>) {
          return StopPoint{};
        } else {
          static_assert(std::is_same_v<T, constraints::PointAt>);
          return PointAt{constraint.target.value, constraint.tolerance.value,
                         constraint.heading.value};
        }
      },
      data);
}

void TrajectoryValues::RestoreConstraint(const ConstraintValues& values,
                                         constraints::ConstraintData& data) {
  const auto get = [&]<typename Value>() -> const Value& {
    if (const auto* cached = std::get_if<Value>(&values)) {
      return *cached;
    }
    throw std::logic_error("evaluation constraint type changed");
  };
  std::visit(
      [&](auto& constraint) {
        using T = std::decay_t<decltype(constraint)>;
        if constexpr (std::is_same_v<T, constraints::MaxLinearVelocity>) {
          constraint.max.value = get.operator()<LinearVelocity>().max;
        } else if constexpr (std::is_same_v<T,
                                            constraints::MaxAngularVelocity>) {
          constraint.max.value = get.operator()<AngularVelocity>().max;
        } else if constexpr (std::is_same_v<T,
                                            constraints::HeadingConstraint>) {
          const auto& cached = get.operator()<Heading>();
          constraint.heading.value = cached.heading;
          constraint.tolerance.value = cached.tolerance;
        } else if constexpr (std::is_same_v<
                                 T, constraints::MaxLinearAcceleration>) {
          constraint.max.value = get.operator()<LinearAcceleration>().max;
        } else if constexpr (std::is_same_v<T, constraints::PointAt>) {
          const auto& cached = get.operator()<PointAt>();
          constraint.target.value = cached.target;
          constraint.tolerance.value = cached.tolerance;
          constraint.heading.value = cached.heading;
        } else {
          static_assert(std::is_same_v<T, constraints::StopPoint>);
          static_cast<void>(get.operator()<StopPoint>());
        }
      },
      data);
}

}  // namespace choreo::document::evaluation::detail
