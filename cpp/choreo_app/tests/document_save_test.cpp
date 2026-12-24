// Copyright (c) Choreo contributors

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "choreo/document/document_persistence.hpp"
#include "choreo/document/document_store.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/persistence_worker.hpp"
#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;
using namespace choreo::document::persistence;
using choreo::document::session::DocumentStore;
namespace fs = std::filesystem;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Function>
void Reject(Function function) {
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error("invalid input was accepted");
}

std::string Read(const fs::path& path) {
  std::ifstream input{path, std::ios::binary};
  return {std::istreambuf_iterator<char>{input}, {}};
}

void TestSave(const fs::path& root) {
  DocumentFiles files{root / "project.chor",
                      {{kTestTrajectoryUuid, root / "route.traj"}},
                      root / "variables.chex"};
  WriteDocumentFileAtomically(files.variables, kConfigSource);
  DocumentStore store{MakeTestDocument()};
  DocumentPersistence persistence;
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "initial save failed");
  auto serialized = SerializeDocument(*store.Snapshot());
  const auto oldTime =
      fs::file_time_type::clock::now() - std::chrono::hours{24};
  fs::last_write_time(files.project, oldTime);
  fs::last_write_time(files.variables, oldTime);
  fs::last_write_time(files.trajectories.at(kTestTrajectoryUuid), oldTime);
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "unchanged save failed");
  Require(fs::last_write_time(files.project) == oldTime &&
              fs::last_write_time(files.variables) == oldTime &&
              fs::last_write_time(files.trajectories.at(kTestTrajectoryUuid)) ==
                  oldTime,
          "unchanged save rewrote files");

  WriteDocumentFileAtomically(files.project,
                              std::string(serialized.project.size(), 'x'));
  WriteDocumentFileAtomically(files.variables,
                              std::string(serialized.variables.size(), 'x'));
  WriteDocumentFileAtomically(
      files.trajectories.at(kTestTrajectoryUuid),
      std::string(serialized.trajectories.at(kTestTrajectoryUuid).size(), 'x'));
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "external edits not replaced");
  Require(Read(files.project) == serialized.project &&
              Read(files.variables) == serialized.variables &&
              Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                  serialized.trajectories.at(kTestTrajectoryUuid),
          "save missed external edits");

  fs::create_directory(root / "alternate");
  DocumentFiles alternate{
      root / "alternate" / "project.chor",
      {{kTestTrajectoryUuid, root / "alternate" / "route.traj"}},
      root / "alternate" / "variables.chex"};
  WriteDocumentFileAtomically(alternate.variables, "old");
  Require(persistence.SaveFiles(store.Snapshot(), alternate).Success() &&
              Read(alternate.project) == serialized.project &&
              Read(alternate.variables) == serialized.variables &&
              Read(alternate.trajectories.at(kTestTrajectoryUuid)) ==
                  serialized.trajectories.at(kTestTrajectoryUuid),
          "cached snapshot was not written to alternate paths");

  auto older = serialized;
  older.project = "{}";
  older.trajectories.at(kTestTrajectoryUuid) = "{}";
  persistence.MarkSaved(older, {});
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid) &&
              persistence.SaveFiles(store.Snapshot(), files).Success() &&
              !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "saving did not replace an independently marked baseline");

  auto failed =
      persistence.SaveFiles(store.Snapshot(), files, {kTestTrajectoryUuid});
  Require(failed.trajectoryErrors.contains(kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid) &&
              !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsVariablesDirty(store.Snapshot()),
          "new-file collision was not reported as a partial failure");
  Require(persistence.SaveFiles(store.Snapshot(), files).Success() &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "retry did not mark trajectory saved");

  fs::remove(files.variables);
  fs::remove(files.project);
  fs::remove(files.trajectories.at(kTestTrajectoryUuid));
  failed = persistence.SaveFiles(store.Snapshot(), files);
  Require(failed.variablesError &&
              persistence.IsVariablesDirty(store.Snapshot()) &&
              !fs::exists(files.variables) && fs::exists(files.project) &&
              fs::exists(files.trajectories.at(kTestTrajectoryUuid)),
          "missing files did not follow their respective policies");
  WriteDocumentFileAtomically(files.variables, "restored");
  Require(persistence.SaveFiles(store.Snapshot(), files, {kTestTrajectoryUuid})
              .trajectoryErrors.contains(kTestTrajectoryUuid),
          "existing new trajectory was overwritten");
  fs::remove(files.trajectories.at(kTestTrajectoryUuid));
  Require(persistence.SaveFiles(store.Snapshot(), files, {kTestTrajectoryUuid})
              .Success(),
          "new trajectory was not created");

  auto changed = *store.Snapshot();
  changed.project.name = "Changed";
  auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed route";
  changed.trajectories = changed.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(changed);
  Require(persistence.SaveFiles(store.Snapshot(), files).Success() &&
              !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "changed snapshot was not saved");
  Require(store.Undo() &&
              persistence.SaveFiles(store.Snapshot(), files).Success() &&
              Read(files.project) == serialized.project &&
              Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                  serialized.trajectories.at(kTestTrajectoryUuid),
          "undo snapshot reused stale serialization");

  const auto hardlink = root / "hardlink.traj";
  std::error_code error;
  fs::create_hard_link(files.trajectories.at(kTestTrajectoryUuid), hardlink,
                       error);
  if (!error) {
    auto alias = files;
    alias.project = hardlink;
    Reject([&] { persistence.SaveFiles(store.Snapshot(), alias); });
    Require(persistence.SaveFiles(store.Snapshot(), files).Success() &&
                !fs::equivalent(files.trajectories.at(kTestTrajectoryUuid),
                                hardlink),
            "unchanged save failed to replace a hard-linked file");
    fs::remove(hardlink);
  }
  auto alias = files;
  alias.project = root / "." / "variables.chex";
  Reject([&] { persistence.SaveFiles(store.Snapshot(), alias); });

  const auto link = root / "linked.traj";
  fs::create_symlink(files.trajectories.at(kTestTrajectoryUuid), link, error);
  if (!error) {
    alias = files;
    alias.project = link;
    Reject([&] { persistence.SaveFiles(store.Snapshot(), alias); });
    alias = files;
    alias.trajectories.at(kTestTrajectoryUuid) = link;
    Require(persistence.SaveFiles(store.Snapshot(), alias).Success() &&
                !fs::is_symlink(link),
            "unchanged save failed to replace a symlink");
  }
}

void TestSharedTrajectorySerialization(const fs::path& root) {
  constexpr auto secondId = "00000000-0000-4000-8000-000000005001";
  auto document = MakeTestDocument();
  auto second = document.trajectories.at(kTestTrajectoryUuid);
  second.uuid = secondId;
  second.params.waypoints[0].uuid = "00000000-0000-4000-8000-000000005002";
  second.params.waypoints[1].uuid = "00000000-0000-4000-8000-000000005003";
  document.trajectories = document.trajectories.set(secondId, second);
  DocumentFiles files{root / "project.chor",
                      {{kTestTrajectoryUuid, root / "first.traj"},
                       {secondId, root / "second.traj"}},
                      root / "variables.chex"};
  WriteDocumentFileAtomically(files.variables, document.variablesSource);
  DocumentStore store{document};
  DocumentPersistence persistence;
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "two-trajectory save failed");
  auto candidate = *store.Snapshot();
  auto first = candidate.trajectories.at(kTestTrajectoryUuid);
  first.name = "Changed first";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, first);
  store.Commit(std::move(candidate));
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "saving first edit failed");
  auto expected = SerializeDocument(*store.Snapshot());
  Require(Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                  expected.trajectories.at(kTestTrajectoryUuid) &&
              Read(files.trajectories.at(secondId)) ==
                  expected.trajectories.at(secondId),
          "shared trajectory serialization was stale");
  candidate = *store.Snapshot();
  second = candidate.trajectories.at(secondId);
  second.name = "Changed second";
  candidate.trajectories = candidate.trajectories.set(secondId, second);
  store.Commit(std::move(candidate));
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "saving second edit failed");
  expected = SerializeDocument(*store.Snapshot());
  Require(Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                  expected.trajectories.at(kTestTrajectoryUuid) &&
              Read(files.trajectories.at(secondId)) ==
                  expected.trajectories.at(secondId),
          "changed trajectory serialization was stale");
}

void TestIndependentPersistence(const fs::path& root) {
  DocumentStore store{MakeTestDocument()};
  const auto original = store.Snapshot();
  auto candidate = *original;
  candidate.project.name = "Changed";
  auto trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed route";
  candidate.trajectories =
      candidate.trajectories.set(trajectory.uuid, trajectory);
  candidate.variablesSource += "\n";
  store.Commit(std::move(candidate));
  const auto current = store.Snapshot();
  const auto revision = store.Revision();

  DocumentPersistence persistence;
  persistence.ResetSaved(SerializeDocument(*original));
  Require(
      !persistence.IsProjectDirty(original) &&
          !persistence.IsTrajectoryFileDirty(original, kTestTrajectoryUuid) &&
          !persistence.IsVariablesDirty(original),
      "independent persistence did not load saved baselines");
  Require(persistence.IsProjectDirty(current) &&
              persistence.IsTrajectoryFileDirty(current, kTestTrajectoryUuid) &&
              persistence.IsVariablesDirty(current) &&
              !persistence.IsProjectDirty(original) &&
              !persistence.IsTrajectoryFileDirty(original, kTestTrajectoryUuid),
          "dirty results did not follow the supplied snapshot");

  std::atomic<bool> correct{true};
  auto checkSnapshot = [&](const std::shared_ptr<const Document>& snapshot,
                           bool expected) {
    for (int i = 0; i < 20; ++i) {
      if (persistence.IsProjectDirty(snapshot) != expected ||
          persistence.IsTrajectoryFileDirty(snapshot, kTestTrajectoryUuid) !=
              expected) {
        correct.store(false, std::memory_order_relaxed);
      }
    }
  };
  std::thread originalReader{checkSnapshot, original, false};
  std::thread currentReader{checkSnapshot, current, true};
  originalReader.join();
  currentReader.join();
  Require(correct.load(std::memory_order_relaxed),
          "concurrent dirty queries mixed different snapshots");

  DocumentFiles files{root / "project.chor",
                      {{kTestTrajectoryUuid, root / "route.traj"}},
                      root / "variables.chex"};
  Reject([&] { persistence.IsProjectDirty({}); });
  Reject([&] { persistence.IsVariablesDirty({}); });
  Reject([&] { persistence.IsTrajectoryFileDirty({}, kTestTrajectoryUuid); });
  Reject([&] { persistence.SaveFiles({}, files); });
  WriteDocumentFileAtomically(files.variables, original->variablesSource);
  Require(persistence.SaveFiles(original, files).Success() &&
              persistence.IsProjectDirty(current) &&
              persistence.IsTrajectoryFileDirty(current, kTestTrajectoryUuid) &&
              persistence.IsVariablesDirty(current) &&
              store.Snapshot() == current && store.Revision() == revision,
          "saving an older snapshot changed the document or marked it clean");

  SaveResult failed;
  failed.trajectoryErrors.emplace(kTestTrajectoryUuid, "write failed");
  persistence.MarkSaved(SerializeDocument(*current), failed);
  Require(!persistence.IsProjectDirty(current) &&
              !persistence.IsVariablesDirty(current) &&
              persistence.IsTrajectoryFileDirty(current, kTestTrajectoryUuid),
          "independent persistence did not track partial save failures");
  persistence.ResetSaved(SerializeDocument(*current));
  Require(!persistence.IsTrajectoryFileDirty(current, kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(original, kTestTrajectoryUuid),
          "reset saved baselines retained a stale dirty result");
}

void TestRelatedSaveSets(const fs::path& root) {
  DocumentFiles files{root / "project.chor",
                      {{kTestTrajectoryUuid, root / "route.traj"}},
                      root / "variables.chex"};
  DocumentStore store{MakeTestDocument()};
  DocumentPersistence persistence;
  WriteDocumentFileAtomically(files.variables, kConfigSource);
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "save-set setup failed");
  const auto original = store.Snapshot();

  auto edit = *store.Snapshot();
  edit.project.name = "Changed project";
  edit.variablesSource += "\nchanged: Number = 1;";
  auto trajectory = edit.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed trajectory";
  edit.trajectories = edit.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(edit);
  const auto older = store.Snapshot();
  const auto serialized = SerializeDocument(*older);
  auto generated = serialized;
  auto generatedTrajectory =
      evaluation::MaterializeTrajectory(*older, kTestTrajectoryUuid);
  generatedTrajectory.snapshot = generatedTrajectory.params;
  generatedTrajectory.config = older->evaluation.config;
  wpi::math::DifferentialSample start;
  auto end = start;
  end.time = wpi::units::second_t{1};
  TrajectoryOutput output;
  output.waypoints = {wpi::units::second_t{0}, wpi::units::second_t{1}};
  output.intervals = {1};
  output.splits = {0};
  output.trajectory = std::optional<wpi::math::DifferentialTrajectory>{
      wpi::math::DifferentialTrajectory{std::vector{start, end}}};
  generatedTrajectory.output = std::move(output);
  generated.trajectories.at(kTestTrajectoryUuid) =
      wpi::util::json{generatedTrajectory}.to_string();

  const auto savedTrajectory = Read(files.trajectories.at(kTestTrajectoryUuid));
  fs::remove(files.variables);
  SaveSet related;
  related.project = true;
  related.variables = true;
  related.trajectories.insert(kTestTrajectoryUuid);
  auto blocked = SaveRelatedSet(files, generated, related);
  Require(
      blocked.variablesError &&
          blocked.trajectoryErrors.contains(kTestTrajectoryUuid) &&
          blocked.trajectoriesNotAttempted.contains(kTestTrajectoryUuid) &&
          Read(files.trajectories.at(kTestTrajectoryUuid)) == savedTrajectory,
      "failed input save did not block related trajectory output");
  persistence.MarkSaved(generated, related, blocked);
  Require(!persistence.IsTrajectoryFileDirty(original, kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid),
          "blocked trajectory write lost its known saved baseline");
  auto invalidRelated = related;
  invalidRelated.variables = false;
  Reject([&] { SaveRelatedSet(files, serialized, invalidRelated); });

  SaveSet selected;
  selected.project = true;
  selected.variables = true;
  auto result = SaveSerializedSet(files, serialized, selected);
  Require(!result.projectError && result.variablesError &&
              result.trajectoryErrors.empty(),
          "save set did not report its partial failure");
  persistence.MarkSaved(serialized, selected, result);
  Require(!persistence.IsProjectDirty(older) &&
              persistence.IsVariablesDirty(older) &&
              persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid),
          "save set changed the baseline of an unselected file");

  WriteDocumentFileAtomically(files.variables, kConfigSource);
  SaveSet retry;
  retry.variables = true;
  result = SaveSerializedSet(files, serialized, retry);
  Require(result.Success(), "retrying variables save failed");
  persistence.MarkSaved(serialized, retry, result);
  Require(!persistence.IsVariablesDirty(older) &&
              persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid),
          "retry modified an unrelated baseline");
  const auto retried = SaveRelatedSet(files, generated, related);
  Require(
      retried.Success() && Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                               generated.trajectories.at(kTestTrajectoryUuid),
      "related save did not resume after input retry");

  auto newerEdit = *older;
  auto newerTrajectory = newerEdit.trajectories.at(kTestTrajectoryUuid);
  newerTrajectory.name = "Newer trajectory";
  newerEdit.trajectories =
      newerEdit.trajectories.set(kTestTrajectoryUuid, newerTrajectory);
  store.Commit(newerEdit);
  SaveSet trajectorySet;
  trajectorySet.trajectories.insert(kTestTrajectoryUuid);
  result = SaveSerializedSet(files, serialized, trajectorySet);
  Require(result.Success(), "saving older trajectory failed");
  persistence.MarkSaved(serialized, trajectorySet, result);
  Require(!persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "older completion marked newer trajectory content saved");

  trajectorySet.newTrajectories.insert(kTestTrajectoryUuid);
  result = SaveSerializedSet(files, serialized, trajectorySet);
  Require(result.trajectoryErrors.contains(kTestTrajectoryUuid),
          "new trajectory collision was not reported");
  persistence.MarkSaved(serialized, trajectorySet, result);
  Require(persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid),
          "failed new trajectory was marked saved");
  fs::remove(files.trajectories.at(kTestTrajectoryUuid));
  result = SaveSerializedSet(files, serialized, trajectorySet);
  Require(result.Success(), "new trajectory retry failed");
  persistence.MarkSaved(serialized, trajectorySet, result);
  Require(!persistence.IsTrajectoryFileDirty(older, kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "new trajectory retry recorded the wrong snapshot");

  trajectorySet.newTrajectories.insert("unknown");
  Reject([&] { SaveSerializedSet(files, serialized, trajectorySet); });
  const auto discovered = DiscoverDocumentFiles(files.project);
  Require(discovered.trajectories == files.trajectories &&
              fs::equivalent(discovered.variables, files.variables),
          "project discovery missed a trajectory or variables file");
  const auto duplicate = root / "duplicate.TRAJ";
  Require(fs::copy_file(files.trajectories.at(kTestTrajectoryUuid), duplicate),
          "could not create duplicate trajectory fixture");
  Reject([&] { DiscoverDocumentFiles(files.project); });
  fs::remove(duplicate);
}

void TestPersistenceWorker(const fs::path& root) {
  DocumentFiles files{root / "project.chor",
                      {{kTestTrajectoryUuid, root / "route.traj"}},
                      root / "variables.chex"};
  DocumentStore store{MakeTestDocument()};
  DocumentPersistence persistence;
  WriteDocumentFileAtomically(files.variables, kConfigSource);
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "worker test setup failed");
  const auto older = store.Snapshot();
  auto edit = *older;
  edit.project.name = "Newer worker snapshot";
  auto trajectory = edit.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Newer worker trajectory";
  edit.trajectories = edit.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(edit);
  const auto newer = store.Snapshot();

  SaveSet saveSet;
  saveSet.project = true;
  saveSet.variables = true;
  saveSet.trajectories.insert(kTestTrajectoryUuid);
  PersistenceWorker worker;
  std::vector<SaveCompletion> completions;
  std::thread::id completionThread;
  const auto complete = [&](SaveCompletion completion) {
    completionThread = std::this_thread::get_id();
    completions.push_back(std::move(completion));
  };
  worker.Submit({older, files, saveSet}, complete);
  worker.Submit({newer, files, saveSet}, complete);
  worker.Stop();

  Require(completions.size() == 2 &&
              completionThread != std::this_thread::get_id() &&
              completions[0].request.snapshot == older &&
              completions[1].request.snapshot == newer &&
              !completions[0].error && !completions[1].error &&
              completions[0].result && completions[0].result->Success() &&
              completions[1].result && completions[1].result->Success(),
          "worker did not drain saves in submission order off-thread");
  Require(
      completions[1].serialized &&
          Read(files.project) == completions[1].serialized->project &&
          Read(files.trajectories.at(kTestTrajectoryUuid)) ==
              completions[1].serialized->trajectories.at(kTestTrajectoryUuid),
      "older worker save overwrote newer content");
  bool stopped = false;
  try {
    worker.Submit({newer, files, saveSet}, complete);
  } catch (const std::logic_error&) {
    stopped = true;
  }
  Require(stopped, "stopped worker accepted a new save");

  fs::remove(files.variables);
  PersistenceWorker failureWorker;
  std::vector<SaveCompletion> failures;
  auto badFiles = files;
  badFiles.trajectories.clear();
  const auto collectFailure = [&](SaveCompletion completion) {
    failures.push_back(std::move(completion));
  };
  failureWorker.Submit({newer, files, saveSet}, collectFailure);
  failureWorker.Submit({newer, badFiles, saveSet}, collectFailure);
  failureWorker.Stop();
  Require(
      failures.size() == 2 && !failures[0].error && failures[0].result &&
          failures[0].result->variablesError &&
          failures[0].result->trajectoryErrors.contains(kTestTrajectoryUuid) &&
          failures[1].error && !failures[1].result,
      "worker did not report per-file and validation failures");
}

void BenchmarkSave(const fs::path& root) {
  auto document = MakeTestDocument();
  DocumentFiles files{root / "project.chor", {}, root / "variables.chex"};
  const auto original = document.trajectories.at(kTestTrajectoryUuid);
  for (int index = 0; index < 100; ++index) {
    auto trajectory = original;
    trajectory.uuid = std::format("00000000-0000-4000-8001-{:012x}", index);
    trajectory.params.waypoints[0].uuid =
        std::format("00000000-0000-4000-8002-{:012x}", index * 2);
    trajectory.params.waypoints[1].uuid =
        std::format("00000000-0000-4000-8002-{:012x}", index * 2 + 1);
    files.trajectories.emplace(trajectory.uuid,
                               root / (trajectory.uuid + ".traj"));
    document.trajectories =
        document.trajectories.set(trajectory.uuid, trajectory);
  }
  files.trajectories.emplace(kTestTrajectoryUuid, root / "original.traj");
  DocumentStore store{document};
  DocumentPersistence persistence;
  WriteDocumentFileAtomically(files.variables, document.variablesSource);
  Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
          "benchmark setup failed");
  constexpr int iterations = 3;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    Require(persistence.SaveFiles(store.Snapshot(), files).Success(),
            "benchmark save failed");
  }
  const auto incrementalEnd = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    auto serialized = SerializeDocument(*store.Snapshot());
    WriteDocumentFileAtomically(files.variables, serialized.variables);
    WriteDocumentFileAtomically(files.project, serialized.project);
    for (const auto& [id, content] : serialized.trajectories) {
      WriteDocumentFileAtomically(files.trajectories.at(id), content);
    }
  }
  const auto rewriteEnd = std::chrono::steady_clock::now();
  std::cout << "101 trajectories, " << iterations << " saves: incremental "
            << std::chrono::duration_cast<std::chrono::milliseconds>(
                   incrementalEnd - start)
                   .count()
            << " ms; serialize and rewrite (without path validation) "
            << std::chrono::duration_cast<std::chrono::milliseconds>(
                   rewriteEnd - incrementalEnd)
                   .count()
            << " ms\n";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) {
    return 1;
  }
  const auto root =
      fs::path{argv[1]} /
      ("document-save-test-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  bool created = false;
  try {
    if (!fs::create_directory(root)) {
      throw std::runtime_error("test directory already exists");
    }
    created = true;
    if (argc == 3 && std::string{argv[2]} == "--benchmark") {
      BenchmarkSave(root);
    } else {
      TestSave(root);
      Require(fs::create_directory(root / "shared"),
              "could not create shared serialization test directory");
      TestSharedTrajectorySerialization(root / "shared");
      Require(fs::create_directory(root / "independent"),
              "could not create independent persistence test directory");
      TestIndependentPersistence(root / "independent");
      Require(fs::create_directory(root / "save-sets"),
              "could not create save-set test directory");
      TestRelatedSaveSets(root / "save-sets");
      Require(fs::create_directory(root / "worker"),
              "could not create worker test directory");
      TestPersistenceWorker(root / "worker");
    }
    fs::remove_all(root);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    std::error_code ignored;
    if (created) {
      fs::remove_all(root, ignored);
    }
    return 1;
  }
}
