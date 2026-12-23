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

namespace choreo::document::history {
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

struct TrajectoryChange {
  struct WaypointChange {
    std::size_t index;
    Waypoint waypoint;
  };

  std::string id;
  std::optional<Trajectory> trajectory;
  bool reuseOutput = false;
  bool reuseWaypoints = false;
  std::vector<WaypointChange> waypoints;
};

}  // namespace

struct SnapshotHistory::Entry {
  Document metadata;
  std::vector<TrajectoryChange> changes;
};

SnapshotHistory::SnapshotHistory(const std::shared_ptr<const Document>& initial,
                                 std::size_t limit)
    : expected_{initial}, limit_{limit} {
  if (!initial) {
    throw std::invalid_argument("history initial snapshot cannot be empty");
  }
}

void SnapshotHistory::CheckCurrent(
    const std::shared_ptr<const Document>& current) const {
  if (!current || expected_.lock() != current) {
    throw std::invalid_argument("history snapshot is not current");
  }
}

void SnapshotHistory::ClearPreviews() {
  undoSnapshot_.reset();
  redoSnapshot_.reset();
}

std::shared_ptr<const SnapshotHistory::Entry> SnapshotHistory::MakeEntry(
    const Document& target, const Document& source) {
  auto entry = std::make_shared<Entry>();
  entry->metadata = target;
  entry->metadata.trajectories = {};
  for (const auto& [id, trajectory] : target.trajectories) {
    const auto* other = source.trajectories.find(id);
    if (other == &trajectory) {
      continue;
    }
    TrajectoryChange change;
    change.id = id;
    change.reuseOutput = other && SameOutput(trajectory.output, other->output);
    auto saved = trajectory;
    if (change.reuseOutput) {
      saved.output.reset();
    }
    if (other &&
        trajectory.params.waypoints.size() == other->params.waypoints.size()) {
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
  for (const auto& [id, trajectory] : source.trajectories) {
    if (!target.trajectories.find(id)) {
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
    if (change.trajectory) {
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

std::shared_ptr<const Document> SnapshotHistory::UndoSnapshot(
    const std::shared_ptr<const Document>& current) const {
  CheckCurrent(current);
  if (undo_.empty()) {
    return nullptr;
  }
  if (!undoSnapshot_) {
    undoSnapshot_ = Apply(*undo_.back(), *current);
  }
  return undoSnapshot_;
}

std::shared_ptr<const Document> SnapshotHistory::RedoSnapshot(
    const std::shared_ptr<const Document>& current) const {
  CheckCurrent(current);
  if (redo_.empty()) {
    return nullptr;
  }
  if (!redoSnapshot_) {
    redoSnapshot_ = Apply(*redo_.back(), *current);
  }
  return redoSnapshot_;
}

void SnapshotHistory::Record(const std::shared_ptr<const Document>& current,
                             const std::shared_ptr<const Document>& next) {
  CheckCurrent(current);
  if (!next) {
    throw std::invalid_argument("history next snapshot cannot be empty");
  }
  if (limit_ != 0) {
    auto entry = MakeEntry(*current, *next);
    undo_.push_back(std::move(entry));
    if (undo_.size() > limit_) {
      undo_.pop_front();
    }
  }
  redo_.clear();
  ClearPreviews();
  expected_ = next;
}

std::shared_ptr<const Document> SnapshotHistory::Undo(
    const std::shared_ptr<const Document>& current) {
  CheckCurrent(current);
  if (undo_.empty()) {
    return nullptr;
  }
  auto previous = UndoSnapshot(current);
  auto inverse = MakeEntry(*current, *previous);
  redo_.push_back(std::move(inverse));
  undo_.pop_back();
  ClearPreviews();
  expected_ = previous;
  return previous;
}

std::shared_ptr<const Document> SnapshotHistory::Redo(
    const std::shared_ptr<const Document>& current) {
  CheckCurrent(current);
  if (redo_.empty()) {
    return nullptr;
  }
  auto next = RedoSnapshot(current);
  auto inverse = MakeEntry(*current, *next);
  undo_.push_back(std::move(inverse));
  redo_.pop_back();
  ClearPreviews();
  expected_ = next;
  return next;
}

}  // namespace choreo::document::history
