// Copyright (c) Choreo contributors

#include "choreo/document/history.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace choreo::document {
namespace {

bool SameBits(double a, double b) {
  return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

bool SameWaypoint(const Waypoint& a, const Waypoint& b) {
  if (a.uuid != b.uuid || a.pose.source != b.pose.source ||
      a.pose.value.has_value() != b.pose.value.has_value() ||
      a.intervals != b.intervals || a.split != b.split ||
      a.fixTranslation != b.fixTranslation || a.fixHeading != b.fixHeading ||
      a.overrideIntervals != b.overrideIntervals) {
    return false;
  }
  if (!a.pose.value) {
    return true;
  }
  const auto& left = *a.pose.value;
  const auto& right = *b.pose.value;
  return SameBits(left.X().value(), right.X().value()) &&
         SameBits(left.Y().value(), right.Y().value()) &&
         SameBits(left.Rotation().Cos(), right.Rotation().Cos()) &&
         SameBits(left.Rotation().Sin(), right.Rotation().Sin());
}

bool SameSample(const wpi::math::HolonomicSample& a,
                const wpi::math::HolonomicSample& b) {
  return SameBits(a.time.value(), b.time.value()) &&
         SameBits(a.pose.X().value(), b.pose.X().value()) &&
         SameBits(a.pose.Y().value(), b.pose.Y().value()) &&
         SameBits(a.pose.Rotation().Cos(), b.pose.Rotation().Cos()) &&
         SameBits(a.pose.Rotation().Sin(), b.pose.Rotation().Sin()) &&
         SameBits(a.velocity.vx.value(), b.velocity.vx.value()) &&
         SameBits(a.velocity.vy.value(), b.velocity.vy.value()) &&
         SameBits(a.velocity.omega.value(), b.velocity.omega.value()) &&
         SameBits(a.acceleration.ax.value(), b.acceleration.ax.value()) &&
         SameBits(a.acceleration.ay.value(), b.acceleration.ay.value()) &&
         SameBits(a.acceleration.alpha.value(), b.acceleration.alpha.value());
}

bool SameSample(const wpi::math::DifferentialSample& a,
                const wpi::math::DifferentialSample& b) {
  return SameSample(static_cast<const wpi::math::HolonomicSample&>(a),
                    static_cast<const wpi::math::HolonomicSample&>(b)) &&
         SameBits(a.leftVelocity.value(), b.leftVelocity.value()) &&
         SameBits(a.rightVelocity.value(), b.rightVelocity.value());
}

bool SameOutput(const std::optional<TrajectoryOutput>& a,
                const std::optional<TrajectoryOutput>& b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  if (!a) {
    return true;
  }
  if (a->intervals != b->intervals || a->splits != b->splits ||
      a->trajectory.index() != b->trajectory.index() ||
      !std::ranges::equal(a->waypoints, b->waypoints,
                          [](auto left, auto right) {
                            return SameBits(left.value(), right.value());
                          })) {
    return false;
  }
  return std::visit(
      [&](const auto& left) {
        using OptionalTrajectory = std::decay_t<decltype(left)>;
        const auto& right = std::get<OptionalTrajectory>(b->trajectory);
        if (left.has_value() != right.has_value()) {
          return false;
        }
        return !left || std::ranges::equal(left->Samples(), right->Samples(),
                                           [](const auto& x, const auto& y) {
                                             return SameSample(x, y);
                                           });
      },
      a->trajectory);
}

struct EvaluationValues {
  std::optional<dimension::Time::Value> targetDt;
  std::vector<std::optional<wpi::math::Pose2d>> waypoints;
  std::vector<constraints::ConstraintData> constraints;
  std::vector<std::optional<dimension::Time::Value>> eventOffsets;

  explicit EvaluationValues(const Trajectory& trajectory)
      : targetDt{trajectory.params.targetDt.value} {
    waypoints.reserve(trajectory.params.waypoints.size());
    for (const auto& waypoint : trajectory.params.waypoints) {
      waypoints.push_back(waypoint.pose.value);
    }
    constraints.reserve(trajectory.params.constraints.size());
    for (const auto& constraint : trajectory.params.constraints) {
      constraints.push_back(constraint.data);
    }
    eventOffsets.reserve(trajectory.events.size());
    for (const auto& event : trajectory.events) {
      eventOffsets.push_back(event.from.offset.value);
    }
  }

  void Restore(Trajectory& trajectory) const {
    if (waypoints.size() != trajectory.params.waypoints.size() ||
        constraints.size() != trajectory.params.constraints.size() ||
        eventOffsets.size() != trajectory.events.size()) {
      throw std::logic_error("history evaluation structure changed");
    }
    trajectory.params.targetDt.value = targetDt;
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
      trajectory.params.waypoints[i].pose.value = waypoints[i];
    }
    for (std::size_t i = 0; i < constraints.size(); ++i) {
      trajectory.params.constraints[i].data = constraints[i];
    }
    for (std::size_t i = 0; i < eventOffsets.size(); ++i) {
      trajectory.events[i].from.offset.value = eventOffsets[i];
    }
  }
};

struct TrajectoryChange {
  struct WaypointChange {
    std::size_t index;
    Waypoint waypoint;
  };

  std::string id;
  std::optional<Trajectory> trajectory;
  std::optional<EvaluationValues> values;
  bool reuseOutput = false;
  bool reuseWaypoints = false;
  std::vector<WaypointChange> waypoints;
};

}  // namespace

struct SnapshotHistory::Entry {
  Document metadata;
  std::vector<TrajectoryChange> changes;
  bool evaluationOnly = false;
};

SnapshotHistory::SnapshotHistory(Document document, std::size_t limit)
    : current_{std::make_shared<const Document>(std::move(document))},
      limit_{limit} {}

std::shared_ptr<const SnapshotHistory::Entry> SnapshotHistory::MakeEntry(
    const Document& target, const Document& source, bool evaluationOnly) {
  auto entry = std::make_shared<Entry>();
  entry->metadata = target;
  entry->metadata.trajectories = {};
  entry->evaluationOnly = evaluationOnly;
  for (const auto& [id, trajectory] : target.trajectories) {
    const auto* other = source.trajectories.find(id);
    if (other == &trajectory) {
      continue;
    }
    if (evaluationOnly) {
      if (!other) {
        throw std::logic_error("history evaluation trajectory missing");
      }
      TrajectoryChange change;
      change.id = id;
      change.values.emplace(trajectory);
      entry->changes.push_back(std::move(change));
    } else {
      TrajectoryChange change;
      change.id = id;
      change.reuseOutput =
          other && SameOutput(trajectory.output, other->output);
      auto saved = trajectory;
      if (change.reuseOutput) {
        saved.output.reset();
      }
      if (other && trajectory.params.waypoints.size() ==
                       other->params.waypoints.size()) {
        change.reuseWaypoints = true;
        for (std::size_t i = 0; i < trajectory.params.waypoints.size(); ++i) {
          if (!SameWaypoint(trajectory.params.waypoints[i],
                            other->params.waypoints[i])) {
            change.waypoints.push_back({i, trajectory.params.waypoints[i]});
          }
        }
        std::vector<Waypoint>{}.swap(saved.params.waypoints);
      }
      change.trajectory = std::move(saved);
      entry->changes.push_back(std::move(change));
    }
  }
  for (const auto& [id, trajectory] : source.trajectories) {
    if (!target.trajectories.find(id)) {
      if (evaluationOnly) {
        throw std::logic_error("history evaluation trajectory added");
      }
      TrajectoryChange change;
      change.id = id;
      entry->changes.push_back(std::move(change));
    }
  }
  return entry;
}

std::shared_ptr<const Document> SnapshotHistory::Apply(const Entry& entry,
                                                       const Document& source) {
  Document result = entry.metadata;
  result.trajectories = source.trajectories;
  for (const auto& change : entry.changes) {
    const auto* existing = source.trajectories.find(change.id);
    if (change.values) {
      if (!existing) {
        throw std::logic_error("history evaluation trajectory missing");
      }
      auto restored = *existing;
      change.values->Restore(restored);
      result.trajectories =
          result.trajectories.set(change.id, std::move(restored));
    } else if (change.trajectory) {
      auto restored = *change.trajectory;
      if (change.reuseWaypoints) {
        if (!existing) {
          throw std::logic_error("history waypoint trajectory missing");
        }
        restored.params.waypoints = existing->params.waypoints;
        for (const auto& waypoint : change.waypoints) {
          restored.params.waypoints.at(waypoint.index) = waypoint.waypoint;
        }
      }
      if (change.reuseOutput) {
        if (!existing) {
          throw std::logic_error("history output trajectory missing");
        }
        restored.output = existing->output;
      }
      result.trajectories =
          result.trajectories.set(change.id, std::move(restored));
    } else {
      result.trajectories = result.trajectories.erase(change.id);
    }
  }
  return std::make_shared<const Document>(std::move(result));
}

std::shared_ptr<const Document> SnapshotHistory::UndoSnapshot() const {
  if (undo_.empty()) {
    return nullptr;
  }
  if (!undoSnapshot_) {
    undoSnapshot_ = Apply(*undo_.back(), *current_);
  }
  return undoSnapshot_;
}

std::shared_ptr<const Document> SnapshotHistory::RedoSnapshot() const {
  if (redo_.empty()) {
    return nullptr;
  }
  if (!redoSnapshot_) {
    redoSnapshot_ = Apply(*redo_.back(), *current_);
  }
  return redoSnapshot_;
}

void SnapshotHistory::Commit(Document document) {
  Commit(std::move(document), false);
}

void SnapshotHistory::Commit(Document document, bool evaluationOnly) {
  auto next = std::make_shared<const Document>(std::move(document));
  if (limit_ != 0) {
    auto entry = MakeEntry(*current_, *next, evaluationOnly);
    undo_.push_back(std::move(entry));
    if (undo_.size() > limit_) {
      undo_.pop_front();
    }
  }
  redo_.clear();
  undoSnapshot_.reset();
  redoSnapshot_.reset();
  current_ = std::move(next);
  ++revision_;
}

bool SnapshotHistory::Undo() {
  if (undo_.empty()) {
    return false;
  }
  auto previous = UndoSnapshot();
  auto inverse = MakeEntry(*current_, *previous, undo_.back()->evaluationOnly);
  redo_.push_back(std::move(inverse));
  current_ = std::move(previous);
  undo_.pop_back();
  undoSnapshot_.reset();
  redoSnapshot_.reset();
  ++revision_;
  return true;
}

bool SnapshotHistory::Redo() {
  if (redo_.empty()) {
    return false;
  }
  auto next = RedoSnapshot();
  auto inverse = MakeEntry(*current_, *next, redo_.back()->evaluationOnly);
  undo_.push_back(std::move(inverse));
  current_ = std::move(next);
  redo_.pop_back();
  undoSnapshot_.reset();
  redoSnapshot_.reset();
  ++revision_;
  return true;
}

}  // namespace choreo::document
