// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "choreo/document/history.hpp"

namespace choreo::document::session {

class DocumentStore {
 public:
  class PreparedReload {
   public:
    PreparedReload(const PreparedReload&) = delete;
    PreparedReload& operator=(const PreparedReload&) = delete;
    PreparedReload(PreparedReload&&) = default;
    PreparedReload& operator=(PreparedReload&&) = default;

   private:
    friend class DocumentStore;
    PreparedReload(const DocumentStore* owner, std::uint64_t revision,
                   const std::shared_ptr<const Document>& source,
                   std::shared_ptr<const Document> snapshot,
                   std::size_t historyLimit);

    const DocumentStore* owner_;
    std::uint64_t revision_;
    std::weak_ptr<const Document> source_;
    std::shared_ptr<const Document> snapshot_;
    history::SnapshotHistory history_;
  };

  using Listener =
      std::function<void(std::shared_ptr<const Document>, std::uint64_t)>;
  using ListenerId = std::uint64_t;

  explicit DocumentStore(Document document, std::size_t historyLimit = 100);
  explicit DocumentStore(DocumentContent document,
                         std::size_t historyLimit = 100);

  std::shared_ptr<const Document> Snapshot() const;
  std::uint64_t Revision() const;
  bool CanUndo() const;
  bool CanRedo() const;
  std::shared_ptr<const Document> UndoSnapshot() const;
  std::shared_ptr<const Document> RedoSnapshot() const;
  // Compares evaluated parameters with the generation snapshot, not the file.
  bool IsTrajectoryDirty(const std::string& id) const;
  bool IsTrajectoryConfigDirty(const std::string& id) const;
  bool AreTrajectoryGenerationInputsDirty(const std::string& id) const;
  ListenerId Subscribe(Listener listener);
  void Unsubscribe(ListenerId id);
  std::vector<std::exception_ptr> TakeNotificationErrors();
  void Commit(DocumentContent document);
  void Commit(DocumentContent document, std::uint64_t expectedRevision);
  void CommitGeneratedTrajectory(Trajectory trajectory);
  void UpdateVariables(std::string source);
  bool Undo();
  bool Redo();
  PreparedReload PrepareReload(const DocumentContent& document) const;
  void Reload(PreparedReload&& prepared);
  void Reload(const DocumentContent& document);

 private:
  bool SameDocument(const Document& left, const Document& right);
  void Publish(std::shared_ptr<const Document> next);
  void SnapshotChanged(const std::shared_ptr<const Document>& previous);
  void Notify();

  std::shared_ptr<const Document> snapshot_;
  history::SnapshotHistory history_;
  std::size_t historyLimit_;
  std::uint64_t revision_ = 0;
  std::set<std::string> validatedTrajectories_;
  std::map<ListenerId, Listener> listeners_;
  std::deque<std::pair<std::shared_ptr<const Document>, std::uint64_t>>
      pendingNotifications_;
  std::vector<std::exception_ptr> notificationErrors_;
  ListenerId nextListenerId_ = 0;
  bool dispatching_ = false;
};

}  // namespace choreo::document::session
