// Copyright (c) Choreo contributors

#include "choreo/document/document_store.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <wpi/util/json.hpp>

#include "choreo/document/evaluation.hpp"
#include "document_evaluation.hpp"
#include "generated_trajectory_validation.hpp"

namespace choreo::document {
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

DocumentStore::SavedFile::SavedFile(std::string content)
    : content{std::move(content)} {}

const wpi::util::json& DocumentStore::SavedFile::Parsed() const {
  if (!parsed) {
    parsed = wpi::util::json::parse_or_throw(content);
  }
  return *parsed;
}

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
  projectDirty_.reset();
  for (auto it = trajectoryDirty_.begin(); it != trajectoryDirty_.end();) {
    if (previous->trajectories.find(it->first) !=
        current->trajectories.find(it->first)) {
      it = trajectoryDirty_.erase(it);
    } else {
      ++it;
    }
  }
}

DocumentStore::DocumentStore(Document document, std::size_t historyLimit)
    : history_{evaluation::EvaluateDocument(document), historyLimit},
      historyLimit_{historyLimit} {}

std::shared_ptr<const Document> DocumentStore::Snapshot() const {
  return history_.Snapshot();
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

bool DocumentStore::IsProjectDirty() const {
  const std::lock_guard lock{*dirtyMutex_};
  if (!projectDirty_) {
    projectDirty_ = !savedProject_ ||
                    wpi::util::json::parse_or_throw(
                        wpi::util::json{Snapshot()->project}.to_string()) !=
                        savedProject_->Parsed();
  }
  return *projectDirty_;
}

bool DocumentStore::IsVariablesDirty() const {
  return !savedVariables_ || *savedVariables_ != Snapshot()->variablesSource;
}

bool DocumentStore::IsTrajectoryDirty(const std::string& id) const {
  return Snapshot()->AreTrajectoryParametersDirty(id);
}

bool DocumentStore::IsTrajectoryConfigDirty(const std::string& id) const {
  return Snapshot()->IsTrajectoryConfigDirty(id);
}

bool DocumentStore::AreTrajectoryGenerationInputsDirty(
    const std::string& id) const {
  return Snapshot()->AreTrajectoryGenerationInputsDirty(id);
}

bool DocumentStore::IsTrajectoryFileDirty(const std::string& id) const {
  const std::lock_guard lock{*dirtyMutex_};
  if (const auto cached = trajectoryDirty_.find(id);
      cached != trajectoryDirty_.end()) {
    return cached->second;
  }
  const auto* trajectory = Snapshot()->trajectories.find(id);
  const auto saved = savedTrajectories_.find(id);
  if (!trajectory && saved == savedTrajectories_.end()) {
    return false;
  }
  bool dirty;
  if (!trajectory || saved == savedTrajectories_.end()) {
    dirty = trajectory || saved != savedTrajectories_.end();
  } else {
    dirty =
        wpi::util::json::parse_or_throw(
            wpi::util::json{*trajectory}.to_string()) != saved->second.Parsed();
  }
  trajectoryDirty_.emplace(id, dirty);
  return dirty;
}

void DocumentStore::Commit(Document document) {
  const auto previous = Snapshot();
  const bool evaluationOnly =
      document.variablesSource != previous->variablesSource &&
      document.trajectories.size() == previous->trajectories.size() &&
      std::ranges::all_of(document.trajectories, [&](const auto& entry) {
        return previous->trajectories.find(entry.first) == &entry.second;
      });
  document.context = previous->context;
  auto evaluated = evaluation::EvaluateDocumentIncremental(document, *previous);
  if (SameDocument(*previous, evaluated)) {
    return;
  }
  history_.Commit(std::move(evaluated), evaluationOnly);
  SnapshotChanged(previous);
  ++revision_;
  Notify();
}

void DocumentStore::Commit(Document document, std::uint64_t expectedRevision) {
  if (expectedRevision != revision_) {
    throw std::invalid_argument("document revision is stale");
  }
  Commit(std::move(document));
}

void DocumentStore::CommitGeneratedTrajectory(Trajectory trajectory,
                                              std::uint64_t expectedRevision) {
  if (expectedRevision != revision_) {
    throw std::invalid_argument("document revision is stale");
  }
  const auto snapshot = Snapshot();
  trajectory =
      detail::ValidateGeneratedTrajectory(*snapshot, std::move(trajectory));
  auto candidate = *snapshot;
  const auto trajectoryId = trajectory.uuid;
  candidate.trajectories =
      candidate.trajectories.set(trajectoryId, std::move(trajectory));
  Commit(std::move(candidate), expectedRevision);
}

void DocumentStore::UpdateVariables(std::string source) {
  auto candidate = *Snapshot();
  candidate.variablesSource = std::move(source);
  Commit(std::move(candidate));
}

bool DocumentStore::Undo() {
  const auto previous = Snapshot();
  if (!history_.Undo()) {
    return false;
  }
  SnapshotChanged(previous);
  ++revision_;
  Notify();
  return true;
}

std::shared_ptr<const Document> DocumentStore::UndoSnapshot() const {
  return history_.UndoSnapshot();
}

std::shared_ptr<const Document> DocumentStore::RedoSnapshot() const {
  return history_.RedoSnapshot();
}

bool DocumentStore::Redo() {
  const auto previous = Snapshot();
  if (!history_.Redo()) {
    return false;
  }
  SnapshotChanged(previous);
  ++revision_;
  Notify();
  return true;
}

SerializedDocument DocumentStore::Serialize() const {
  return SerializeDocument(*Snapshot());
}

SerializedDocument SerializeDocument(const Document& document) {
  SerializedDocument result{wpi::util::json{document.project}.to_string(),
                            {},
                            document.variablesSource};
  for (const auto& [id, trajectory] : document.trajectories) {
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    result.trajectories.emplace(id, wpi::util::json{trajectory}.to_string());
  }
  return result;
}

void DocumentStore::MarkSaved(SerializedDocument serialized,
                              const SaveResult& result) {
  projectDirty_.reset();
  if (result.projectError) {
    savedProject_.reset();
  } else {
    savedProject_.emplace(std::move(serialized.project));
  }
  if (result.variablesError) {
    savedVariables_.reset();
  } else {
    savedVariables_ = std::move(serialized.variables);
  }
  for (auto& [id, content] : serialized.trajectories) {
    trajectoryDirty_.erase(id);
    if (result.trajectoryErrors.contains(id)) {
      savedTrajectories_.erase(id);
    } else {
      savedTrajectories_.insert_or_assign(id, SavedFile{std::move(content)});
    }
  }
}

void DocumentStore::Reload(const SerializedDocument& serialized) {
  const auto previous = Snapshot();
  Document candidate;
  candidate.project =
      wpi::util::json::parse_or_throw(serialized.project).get<Project>();
  candidate.variablesSource = serialized.variables;
  for (const auto& [id, content] : serialized.trajectories) {
    auto trajectory =
        wpi::util::json::parse_or_throw(content).get<Trajectory>();
    if (id != trajectory.uuid) {
      throw std::invalid_argument("trajectory key does not match UUID");
    }
    candidate.trajectories =
        candidate.trajectories.set(id, std::move(trajectory));
  }
  SnapshotHistory replacement{evaluation::EvaluateDocument(candidate),
                              historyLimit_};
  history_ = std::move(replacement);
  savedProject_.emplace(serialized.project);
  savedVariables_ = serialized.variables;
  savedTrajectories_.clear();
  for (const auto& [id, content] : serialized.trajectories) {
    savedTrajectories_.emplace(id, SavedFile{content});
  }
  SnapshotChanged(previous);
  trajectoryDirty_.clear();
  ++revision_;
  Notify();
}

}  // namespace choreo::document
