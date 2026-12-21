// Copyright (c) Choreo contributors

#include "choreo/document/document_store.hpp"

#include <memory>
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

bool SameDocument(const Document& left, const Document& right) {
  if (left.variablesSource != right.variablesSource ||
      wpi::util::json{left.project} != wpi::util::json{right.project} ||
      left.trajectories.size() != right.trajectories.size()) {
    return false;
  }
  for (const auto& [id, trajectory] : left.trajectories) {
    const auto* other = right.trajectories.find(id);
    if (!other || wpi::util::json{trajectory} != wpi::util::json{*other}) {
      return false;
    }
  }
  return true;
}

}  // namespace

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
  return !savedProject_ ||
         wpi::util::json::parse_or_throw(
             wpi::util::json{Snapshot()->project}.to_string()) !=
             wpi::util::json::parse_or_throw(*savedProject_);
}

bool DocumentStore::IsVariablesDirty() const {
  return !savedVariables_ || *savedVariables_ != Snapshot()->variablesSource;
}

bool DocumentStore::IsTrajectoryDirty(const std::string& id) const {
  const auto* trajectory = Snapshot()->trajectories.find(id);
  const auto saved = savedTrajectories_.find(id);
  if (!trajectory || saved == savedTrajectories_.end()) {
    return trajectory || saved != savedTrajectories_.end();
  }
  return wpi::util::json::parse_or_throw(
             wpi::util::json{*trajectory}.to_string()) !=
         wpi::util::json::parse_or_throw(saved->second);
}

void DocumentStore::Commit(Document document) {
  document.context = Snapshot()->context;
  auto evaluated =
      evaluation::EvaluateDocumentIncremental(document, *Snapshot());
  if (SameDocument(*Snapshot(), evaluated)) {
    return;
  }
  history_.Commit(std::move(evaluated));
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
  if (!history_.Undo()) {
    return false;
  }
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
  if (!history_.Redo()) {
    return false;
  }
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
  if (result.projectError) {
    savedProject_.reset();
  } else {
    savedProject_ = std::move(serialized.project);
  }
  if (result.variablesError) {
    savedVariables_.reset();
  } else {
    savedVariables_ = std::move(serialized.variables);
  }
  for (auto& [id, content] : serialized.trajectories) {
    if (result.trajectoryErrors.contains(id)) {
      savedTrajectories_.erase(id);
    } else {
      savedTrajectories_[id] = std::move(content);
    }
  }
}

void DocumentStore::Reload(const SerializedDocument& serialized) {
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
  savedProject_ = serialized.project;
  savedVariables_ = serialized.variables;
  savedTrajectories_ = serialized.trajectories;
  ++revision_;
  Notify();
}

}  // namespace choreo::document
