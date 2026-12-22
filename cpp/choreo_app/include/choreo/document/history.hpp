// Copyright (c) Choreo contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <utility>

#include "choreo/document/store.hpp"

namespace choreo::document {

class SnapshotHistory {
 public:
  explicit SnapshotHistory(Document document, std::size_t limit = 100);

  std::shared_ptr<const Document> Snapshot() const { return current_; }
  std::uint64_t Revision() const { return revision_; }
  bool CanUndo() const { return !undo_.empty(); }
  bool CanRedo() const { return !redo_.empty(); }
  std::shared_ptr<const Document> UndoSnapshot() const;
  std::shared_ptr<const Document> RedoSnapshot() const;

  void Commit(Document document);
  bool Undo();
  bool Redo();

 private:
  friend class DocumentStore;
  struct Entry;
  void Commit(Document document, bool evaluationOnly);
  static std::shared_ptr<const Entry> MakeEntry(const Document& target,
                                                const Document& source,
                                                bool evaluationOnly);
  static std::shared_ptr<const Document> Apply(const Entry& entry,
                                               const Document& source);

  std::shared_ptr<const Document> current_;
  std::deque<std::shared_ptr<const Entry>> undo_;
  std::deque<std::shared_ptr<const Entry>> redo_;
  mutable std::shared_ptr<const Document> undoSnapshot_;
  mutable std::shared_ptr<const Document> redoSnapshot_;
  std::size_t limit_;
  std::uint64_t revision_ = 0;
};

}  // namespace choreo::document
