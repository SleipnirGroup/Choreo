// Copyright (c) Choreo contributors

#include "choreo/document/document_store.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/evaluation.hpp"
#include "choreo/document/generation_queries.hpp"
#include "detail/generated_trajectory_validation.hpp"

namespace choreo::document::session {
namespace {

bool DefinitelyDifferent(const Trajectory& left, const Trajectory& right) {
  const auto& a = left.params;
  const auto& b = right.params;
  if (left.uuid != right.uuid || left.name != right.name ||
      left.version != right.version || a.targetDt.source != b.targetDt.source ||
      a.waypoints.size() != b.waypoints.size() ||
      a.constraints.size() != b.constraints.size() ||
      left.events.size() != right.events.size()) {
    return true;
  }
  for (std::size_t i = 0; i < a.waypoints.size(); ++i) {
    const auto& x = a.waypoints[i];
    const auto& y = b.waypoints[i];
    if (x.uuid != y.uuid || x.pose.source != y.pose.source ||
        x.intervals != y.intervals || x.split != y.split ||
        x.fixTranslation != y.fixTranslation || x.fixHeading != y.fixHeading ||
        x.overrideIntervals != y.overrideIntervals) {
      return true;
    }
  }
  for (std::size_t i = 0; i < a.constraints.size(); ++i) {
    const auto& x = a.constraints[i];
    const auto& y = b.constraints[i];
    if (x.uuid != y.uuid || x.from != y.from || x.to != y.to ||
        x.enabled != y.enabled || x.data.index() != y.data.index()) {
      return true;
    }
  }
  for (std::size_t i = 0; i < left.events.size(); ++i) {
    const auto& x = left.events[i];
    const auto& y = right.events[i];
    if (x.uuid != y.uuid || x.name != y.name || x.enabled != y.enabled ||
        x.from.target != y.from.target ||
        x.from.offset.source != y.from.offset.source) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool DocumentStore::SameDocument(const Document& left, const Document& right) {
  if (left.variablesSource != right.variablesSource ||
      wpi::util::json{left.project} != wpi::util::json{right.project} ||
      left.trajectories.size() != right.trajectories.size()) {
    return false;
  }
  for (const auto& [id, trajectory] : left.trajectories) {
    const auto* other = right.trajectories.find(id);
    if (!other) {
      return false;
    }
    if (&trajectory == other) {
      // Shared trajectories must still pass serialization validation once.
      if (!validatedTrajectories_.contains(id)) {
        static_cast<void>(wpi::util::json{trajectory});
        validatedTrajectories_.insert(id);
      }
    } else if (DefinitelyDifferent(trajectory, *other)) {
      if (!validatedTrajectories_.contains(id)) {
        static_cast<void>(wpi::util::json{trajectory});
        validatedTrajectories_.insert(id);
      }
      static_cast<void>(wpi::util::json{*other});
      return false;
    } else {
      if (wpi::util::json{trajectory} != wpi::util::json{*other}) {
        return false;
      }
      validatedTrajectories_.insert(id);
    }
  }
  return true;
}

void DocumentStore::SnapshotChanged(
    const std::shared_ptr<const Document>& previous) {
  const auto current = Snapshot();
  for (auto it = validatedTrajectories_.begin();
       it != validatedTrajectories_.end();) {
    if (previous->trajectories.find(*it) != current->trajectories.find(*it)) {
      it = validatedTrajectories_.erase(it);
    } else {
      ++it;
    }
  }
}

void DocumentStore::Publish(std::shared_ptr<const Document> next) {
  const auto previous = std::exchange(snapshot_, std::move(next));
  SnapshotChanged(previous);
  ++revision_;
  Notify();
}

DocumentStore::DocumentStore(Document document, std::size_t historyLimit)
    : snapshot_{std::make_shared<const Document>(
          evaluation::EvaluateDocument(document))},
      history_{snapshot_, historyLimit},
      historyLimit_{historyLimit} {}

DocumentStore::DocumentStore(DocumentContent document, std::size_t historyLimit)
    : DocumentStore{Document{std::move(document)}, historyLimit} {}

std::shared_ptr<const Document> DocumentStore::Snapshot() const {
  return snapshot_;
}
std::uint64_t DocumentStore::Revision() const {
  return revision_;
}
bool DocumentStore::CanUndo() const {
  return history_.CanUndo();
}
bool DocumentStore::CanRedo() const {
  return history_.CanRedo();
}

DocumentStore::ListenerId DocumentStore::Subscribe(Listener listener) {
  if (!listener) {
    throw std::invalid_argument("listener cannot be empty");
  }
  const auto id = nextListenerId_++;
  listeners_.emplace(id, std::move(listener));
  return id;
}

void DocumentStore::Unsubscribe(ListenerId id) {
  listeners_.erase(id);
}

std::vector<std::exception_ptr> DocumentStore::TakeNotificationErrors() {
  return std::exchange(notificationErrors_, {});
}

void DocumentStore::Notify() {
  pendingNotifications_.emplace_back(Snapshot(), revision_);
  if (dispatching_) {
    return;
  }
  dispatching_ = true;
  try {
    while (!pendingNotifications_.empty()) {
      auto notification = std::move(pendingNotifications_.front());
      pendingNotifications_.pop_front();
      std::vector<Listener> listeners;
      listeners.reserve(listeners_.size());
      for (const auto& [id, listener] : listeners_) {
        listeners.push_back(listener);
      }
      for (const auto& listener : listeners) {
        try {
          listener(notification.first, notification.second);
        } catch (...) {
          notificationErrors_.push_back(std::current_exception());
        }
      }
    }
    dispatching_ = false;
  } catch (...) {
    dispatching_ = false;
    throw;
  }
}

bool DocumentStore::IsTrajectoryDirty(const std::string& id) const {
  return queries::AreTrajectoryParametersDirty(*Snapshot(), id);
}

bool DocumentStore::IsTrajectoryConfigDirty(const std::string& id) const {
  return queries::IsTrajectoryConfigDirty(*Snapshot(), id);
}

bool DocumentStore::AreTrajectoryGenerationInputsDirty(
    const std::string& id) const {
  return queries::AreTrajectoryGenerationInputsDirty(*Snapshot(), id);
}

void DocumentStore::Commit(DocumentContent document) {
  const auto previous = Snapshot();
  auto evaluated = evaluation::EvaluateDocumentIncremental(document, *previous);
  if (SameDocument(*previous, evaluated)) {
    return;
  }
  auto next = std::make_shared<const Document>(std::move(evaluated));
  history_.Record(previous, next);
  Publish(std::move(next));
}

void DocumentStore::Commit(DocumentContent document,
                           std::uint64_t expectedRevision) {
  if (expectedRevision != revision_) {
    throw std::invalid_argument("document revision is stale");
  }
  Commit(std::move(document));
}

void DocumentStore::CommitGeneratedTrajectory(Trajectory trajectory) {
  const auto snapshot = Snapshot();
  trajectory =
      detail::ValidateGeneratedTrajectory(*snapshot, std::move(trajectory));
  DocumentContent candidate = *snapshot;
  const auto trajectoryId = trajectory.uuid;
  candidate.trajectories =
      candidate.trajectories.set(trajectoryId, std::move(trajectory));
  Commit(std::move(candidate));
}

void DocumentStore::UpdateVariables(std::string source) {
  DocumentContent candidate = *Snapshot();
  candidate.variablesSource = std::move(source);
  Commit(std::move(candidate));
}

bool DocumentStore::Undo() {
  const auto previous = Snapshot();
  auto restored = history_.Undo(previous);
  if (!restored) {
    return false;
  }
  Publish(std::move(restored));
  return true;
}

std::shared_ptr<const Document> DocumentStore::UndoSnapshot() const {
  return history_.UndoSnapshot(snapshot_);
}

std::shared_ptr<const Document> DocumentStore::RedoSnapshot() const {
  return history_.RedoSnapshot(snapshot_);
}

bool DocumentStore::Redo() {
  const auto previous = Snapshot();
  auto restored = history_.Redo(previous);
  if (!restored) {
    return false;
  }
  Publish(std::move(restored));
  return true;
}

DocumentStore::PreparedReload::PreparedReload(
    const DocumentStore* owner, std::uint64_t revision,
    const std::shared_ptr<const Document>& source,
    std::shared_ptr<const Document> snapshot, std::size_t historyLimit)
    : owner_{owner},
      revision_{revision},
      source_{source},
      snapshot_{std::move(snapshot)},
      history_{snapshot_, historyLimit} {}

DocumentStore::PreparedReload DocumentStore::PrepareReload(
    const DocumentContent& document) const {
  return PreparedReload{
      this, revision_, snapshot_,
      std::make_shared<const Document>(evaluation::EvaluateDocument(document)),
      historyLimit_};
}

void DocumentStore::Reload(PreparedReload&& prepared) {
  if (prepared.owner_ != this || prepared.revision_ != revision_ ||
      prepared.source_.lock() != snapshot_ || !prepared.snapshot_) {
    throw std::invalid_argument(
        "prepared reload is stale or belongs to another session");
  }
  history_ = std::move(prepared.history_);
  Publish(std::move(prepared.snapshot_));
}

void DocumentStore::Reload(const DocumentContent& document) {
  Reload(PrepareReload(document));
}

}  // namespace choreo::document::session
