// Copyright (c) Choreo contributors

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include "choreo/document/document_store.hpp"
#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;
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
  throw std::runtime_error("invalid paths were accepted");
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
  Require(store.SaveFiles(files).Success(), "initial save failed");
  auto serialized = store.Serialize();
  const auto oldTime =
      fs::file_time_type::clock::now() - std::chrono::hours{24};
  fs::last_write_time(files.project, oldTime);
  fs::last_write_time(files.variables, oldTime);
  fs::last_write_time(files.trajectories.at(kTestTrajectoryUuid), oldTime);
  Require(store.SaveFiles(files).Success(), "unchanged save failed");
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
  Require(store.SaveFiles(files).Success(), "external edits not replaced");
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
  Require(store.SaveFiles(alternate).Success() &&
              Read(alternate.project) == serialized.project &&
              Read(alternate.variables) == serialized.variables &&
              Read(alternate.trajectories.at(kTestTrajectoryUuid)) ==
                  serialized.trajectories.at(kTestTrajectoryUuid),
          "cached snapshot was not written to alternate paths");

  auto older = serialized;
  older.project = "{}";
  older.trajectories.at(kTestTrajectoryUuid) = "{}";
  store.MarkSaved(older, {});
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid) &&
              store.SaveFiles(files).Success() && !store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "saving did not replace an independently marked baseline");

  auto failed = store.SaveFiles(files, {kTestTrajectoryUuid});
  Require(failed.trajectoryErrors.contains(kTestTrajectoryUuid) &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid) &&
              !store.IsProjectDirty() && !store.IsVariablesDirty(),
          "new-file collision was not reported as a partial failure");
  Require(store.SaveFiles(files).Success() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "retry did not mark trajectory saved");

  fs::remove(files.variables);
  fs::remove(files.project);
  fs::remove(files.trajectories.at(kTestTrajectoryUuid));
  failed = store.SaveFiles(files);
  Require(failed.variablesError && store.IsVariablesDirty() &&
              !fs::exists(files.variables) && fs::exists(files.project) &&
              fs::exists(files.trajectories.at(kTestTrajectoryUuid)),
          "missing files did not follow their respective policies");
  WriteDocumentFileAtomically(files.variables, "restored");
  Require(store.SaveFiles(files, {kTestTrajectoryUuid})
              .trajectoryErrors.contains(kTestTrajectoryUuid),
          "existing new trajectory was overwritten");
  fs::remove(files.trajectories.at(kTestTrajectoryUuid));
  Require(store.SaveFiles(files, {kTestTrajectoryUuid}).Success(),
          "new trajectory was not created");

  auto changed = *store.Snapshot();
  changed.project.name = "Changed";
  auto trajectory = changed.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed route";
  changed.trajectories = changed.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(changed);
  Require(store.SaveFiles(files).Success() && !store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "changed snapshot was not saved");
  Require(store.Undo() && store.SaveFiles(files).Success() &&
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
    Reject([&] { store.SaveFiles(alias); });
    Require(store.SaveFiles(files).Success() &&
                !fs::equivalent(files.trajectories.at(kTestTrajectoryUuid),
                                hardlink),
            "unchanged save failed to replace a hard-linked file");
    fs::remove(hardlink);
  }
  auto alias = files;
  alias.project = root / "." / "variables.chex";
  Reject([&] { store.SaveFiles(alias); });

  const auto link = root / "linked.traj";
  fs::create_symlink(files.trajectories.at(kTestTrajectoryUuid), link, error);
  if (!error) {
    alias = files;
    alias.project = link;
    Reject([&] { store.SaveFiles(alias); });
    alias = files;
    alias.trajectories.at(kTestTrajectoryUuid) = link;
    Require(store.SaveFiles(alias).Success() && !fs::is_symlink(link),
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
  Require(store.SaveFiles(files).Success(), "two-trajectory save failed");
  auto candidate = *store.Snapshot();
  auto first = candidate.trajectories.at(kTestTrajectoryUuid);
  first.name = "Changed first";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, first);
  store.Commit(std::move(candidate));
  Require(store.SaveFiles(files).Success(), "saving first edit failed");
  auto expected = store.Serialize();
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
  Require(store.SaveFiles(files).Success(), "saving second edit failed");
  expected = store.Serialize();
  Require(Read(files.trajectories.at(kTestTrajectoryUuid)) ==
                  expected.trajectories.at(kTestTrajectoryUuid) &&
              Read(files.trajectories.at(secondId)) ==
                  expected.trajectories.at(secondId),
          "changed trajectory serialization was stale");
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
  WriteDocumentFileAtomically(files.variables, document.variablesSource);
  Require(store.SaveFiles(files).Success(), "benchmark setup failed");
  constexpr int iterations = 3;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    Require(store.SaveFiles(files).Success(), "benchmark save failed");
  }
  const auto incrementalEnd = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    auto serialized = store.Serialize();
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
