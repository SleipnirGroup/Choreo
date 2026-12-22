// Copyright (c) Choreo contributors

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <wpi/math/geometry/Pose2d.hpp>
#include <wpi/util/json.hpp>

#include "choreo/document/codegen.hpp"
#include "choreo/document/codegen/java.hpp"
#include "choreo/document/codegen/ordering.hpp"
#include "choreo/document/document_store.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/robot_metrics.hpp"
#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;

void Require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Function>
void Reject(Function&& function) {
  bool rejected = false;
  try {
    function();
  } catch (const std::exception&) {
    rejected = true;
  }
  Require(rejected, "invalid operation was accepted");
}

void TestPublicationAndDraftHistory() {
  DocumentStore store{MakeTestDocument()};
  const auto original = store.Snapshot();
  for (const auto& diagnostic : original->diagnostics) {
    std::cerr << diagnostic.field << ": " << diagnostic.message << '\n';
  }
  Require(original->variablesValid && original->configValid &&
              original->CanGenerate(kTestTrajectoryUuid),
          "valid source did not materialize config and trajectory");
  Require(original->project.config->mass.value() == 5,
          "config was not evaluated in SI units");
  const auto& config = *original->project.config;
  Require(config.inertia.value() == 3 && config.radius.value() == 0.05 &&
              config.motor.stallTorque.value() == 1 &&
              std::abs(config.motor.freeSpeed.value() - 2 * std::numbers::pi) <
                  1e-9 &&
              config.wheels.differential->trackwidth.value() == 0.5,
          "typed config fields did not retain evaluated SI values");
  const auto metrics = evaluation::EvaluateRobotMetrics(original->project);
  Require(std::abs(metrics.motorAcceleration - 96) < 1e-9 &&
              std::abs(metrics.floorSpeed - std::numbers::pi / 60) < 1e-9 &&
              std::abs(metrics.floorAcceleration - 9.81) < 1e-9 &&
              std::abs(metrics.angularAcceleration - 4.0875) < 1e-9,
          "robot metrics did not use evaluated SI values");
  Require(original->trajectories.at(kTestTrajectoryUuid)
                  .params.waypoints.front()
                  .pose.value->X()
                  .value() == 2,
          "waypoint did not use the variables document");
  store.UpdateVariables(std::string{kConfigSource} +
                        "broken: Length = missing;\n");
  Require(!store.Snapshot()->variablesValid &&
              !store.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              !store.Snapshot()->diagnostics.empty(),
          "invalid draft was not diagnosed and generation-blocked");
  Require(
      store.Snapshot()->context.evaluate("length").value() == 2 &&
          original->variablesValid &&
          store.Serialize().variables.ends_with("broken: Length = missing;\n"),
      "invalid draft replaced the published context or was not savable");
  Require(
      store.Undo() && store.Snapshot()->variablesValid && store.Redo() &&
          !store.Snapshot()->variablesValid,
      "variables text and publication state did not participate in history");
  auto changed = std::string{kConfigSource};
  changed.replace(changed.find("2 m"), 3, "3 m");
  changed.replace(changed.find("5 kg"), 4, "-5 kg");
  store.UpdateVariables(changed);
  Require(
      store.Snapshot()->variablesValid && !store.Snapshot()->configValid &&
          store.Snapshot()->context.evaluate("length").value() == 3 &&
          store.Snapshot()->project.config->mass.value() == 5,
      "invalid config blocked valid variable publication or lost its cache");
  Reject(
      [&] { codegen::java::RenderVariables(*store.Snapshot(), "frc.robot"); });
  DocumentStore restarted{MakeTestDocument()};
  restarted.Reload(store.Serialize());
  Require(!restarted.Snapshot()->configValid,
          "reloading treated cached config as currently valid");
}

void TestActiveInputsAndIdentity() {
  auto document = MakeTestDocument();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  constraints::Constraint constraint;
  constraint.uuid = kTestConstraintUuid;
  constraint.enabled = false;
  constraint.from = kTestStartEventUuid;
  constraint.data = constraints::PointAt{{"missing", std::nullopt},
                                         {"-1 rad", std::nullopt},
                                         {"missing", std::nullopt}};
  trajectory.params.constraints.push_back(constraint);
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  DocumentStore store{document};
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "disabled invalid constraint blocked generation");
  trajectory.params.constraints.front().enabled = true;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(document);
  Require(!store.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              !store.Snapshot()->diagnostics.empty(),
          "enabled unresolved constraint was not diagnosed");
  auto& active = trajectory.params.constraints.front();
  active.from = kTestWaypointUuid;
  active.data = constraints::MaxLinearVelocity{{"2 m/s", std::nullopt}};
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(document);
  const auto& evaluated = store.Snapshot()
                              ->trajectories.at(kTestTrajectoryUuid)
                              .params.constraints.front();
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              std::get<constraints::MaxLinearVelocity>(evaluated.data)
                      .max.value->value() == 2,
          "active constraint was not evaluated");
  active.data = constraints::StopPoint{};
  active.to = kTestEndWaypointUuid;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  Reject([&] { store.Commit(document); });
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "rejected stop point range changed the current snapshot");
  trajectory.params.constraints.clear();
  trajectory.params.waypoints.back().uuid = kTestWaypointUuid;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  Reject([&] { store.Commit(document); });
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "failed identity validation changed the current snapshot");
}

void TestIncrementalEvaluation() {
  constexpr auto secondId = "00000000-0000-4000-8000-000000003001";
  auto document = MakeTestDocument();
  auto second = document.trajectories.at(kTestTrajectoryUuid);
  second.uuid = secondId;
  second.params.waypoints[0].uuid = "00000000-0000-4000-8000-000000003002";
  second.params.waypoints[1].uuid = "00000000-0000-4000-8000-000000003003";
  second.params.waypoints[0].pose.source = "missing";
  document.trajectories = document.trajectories.set(secondId, second);
  for (int index = 0; index < 40; ++index) {
    auto additional = second;
    additional.uuid = std::format("00000000-0000-4000-8002-{:012x}", index * 3);
    additional.params.waypoints[0].uuid =
        std::format("00000000-0000-4000-8002-{:012x}", index * 3 + 1);
    additional.params.waypoints[1].uuid =
        std::format("00000000-0000-4000-8002-{:012x}", index * 3 + 2);
    const auto id = additional.uuid;
    document.trajectories =
        document.trajectories.set(id, std::move(additional));
  }
  DocumentStore store{document};

  auto compareFull = [&](Document candidate) {
    candidate.context = store.Snapshot()->context;
    const auto expected = evaluation::EvaluateDocument(candidate);
    const auto serialized = SerializeDocument(expected);
    store.Commit(std::move(candidate));
    const auto actual = store.Snapshot();
    const auto actualSerialized = store.Serialize();
    Require(actualSerialized.project == serialized.project &&
                actualSerialized.trajectories == serialized.trajectories &&
                actualSerialized.variables == serialized.variables &&
                actual->variablesValid == expected.variablesValid &&
                actual->configValid == expected.configValid &&
                actual->diagnostics.size() == expected.diagnostics.size(),
            "incremental evaluation differs from full evaluation");
    for (std::size_t i = 0; i < expected.diagnostics.size(); ++i) {
      Require(
          actual->diagnostics[i].objectId == expected.diagnostics[i].objectId &&
              actual->diagnostics[i].field == expected.diagnostics[i].field &&
              actual->diagnostics[i].message == expected.diagnostics[i].message,
          "incremental diagnostics differ from full evaluation");
    }
  };

  const auto original = store.Snapshot();
  auto candidate = *original;
  auto trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);
  bool shared = false;
  for (const auto& [id, oldTrajectory] : original->trajectories) {
    if (id != kTestTrajectoryUuid &&
        store.Snapshot()->trajectories.find(id) == &oldTrajectory) {
      shared = true;
      break;
    }
  }
  Require(shared, "unchanged trajectory was not structurally shared");
  Require(!store.Snapshot()->CanGenerate(secondId),
          "reused trajectory lost its diagnostics");

  candidate = *store.Snapshot();
  candidate.project.name = "Updated project";
  compareFull(candidate);

  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("2 m"), 3,
                                    "4 m");
  compareFull(candidate);
  Require(store.Snapshot()
                  ->trajectories.at(kTestTrajectoryUuid)
                  .params.waypoints.front()
                  .pose.value->X()
                  .value() == 4,
          "variable edit did not update a dependent waypoint");

  candidate = *store.Snapshot();
  candidate.variablesSource += "\nextra: Length = 1 m;\n";
  compareFull(candidate);
  candidate = *store.Snapshot();
  candidate.variablesSource += "\nbroken: Length = missing;\n";
  compareFull(candidate);
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Invalid variables";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);
  candidate = *store.Snapshot();
  candidate.variablesSource = kConfigSource;
  compareFull(candidate);

  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("5 kg"), 4,
                                    "-5 kg");
  compareFull(candidate);
  candidate = *store.Snapshot();
  candidate.project.name = "Invalid config";
  compareFull(candidate);
  candidate = *store.Snapshot();
  candidate.variablesSource = kConfigSource;
  compareFull(candidate);

  candidate = *store.Snapshot();
  candidate.trajectories = candidate.trajectories.erase(secondId);
  compareFull(candidate);
  Require(store.Undo(), "incremental commit could not be undone");
  Require(store.Snapshot()->trajectories.find(secondId),
          "undo did not restore the removed trajectory");
  Require(store.Redo(), "incremental commit could not be redone");
  Require(!store.Snapshot()->trajectories.find(secondId),
          "redo did not remove the trajectory");
  candidate = *store.Snapshot();
  candidate.trajectories = candidate.trajectories.set(secondId, second);
  compareFull(candidate);

  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints[0].uuid = second.params.waypoints[0].uuid;
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  Reject([&] { store.Commit(candidate); });
}

void TestVariableDependencyInvalidation() {
  auto document = MakeTestDocument();
  document.variablesSource =
      "other: Length = 1 m;\nbase: Length = 2 m;\n"
      "derived: Length = other * 2;\ndelay: Time = 0.02 s;\n" +
      document.variablesSource;
  auto dependent = document.trajectories.at(kTestTrajectoryUuid);
  dependent.params.waypoints[0].pose.source = "Pose(derived, 0 m, 0 rad)";
  dependent.params.targetDt.source = "delay";
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, dependent);
  for (int index = 0; index < 40; ++index) {
    auto independent = dependent;
    independent.uuid =
        std::format("00000000-0000-4000-8003-{:012x}", index * 3);
    independent.params.waypoints[0].uuid =
        std::format("00000000-0000-4000-8003-{:012x}", index * 3 + 1);
    independent.params.waypoints[1].uuid =
        std::format("00000000-0000-4000-8003-{:012x}", index * 3 + 2);
    independent.params.waypoints[0].pose.source = "Pose(length, 0 m, 0 rad)";
    independent.params.targetDt.source = "0.02 s";
    const auto id = independent.uuid;
    document.trajectories =
        document.trajectories.set(id, std::move(independent));
  }
  DocumentStore store{document};
  auto compareFull = [&](Document candidate, double expectedX) {
    const auto before = store.Snapshot();
    candidate.context = before->context;
    const auto expected = evaluation::EvaluateDocument(candidate);
    const auto expectedSerialized = SerializeDocument(expected);
    store.Commit(std::move(candidate));
    const auto actual = store.Snapshot();
    const auto actualSerialized = store.Serialize();
    Require(
        actualSerialized.project == expectedSerialized.project &&
            actualSerialized.trajectories == expectedSerialized.trajectories &&
            actualSerialized.variables == expectedSerialized.variables &&
            actual->diagnostics.size() == expected.diagnostics.size(),
        "dependency invalidation differs from full evaluation");
    for (std::size_t i = 0; i < expected.diagnostics.size(); ++i) {
      Require(
          actual->diagnostics[i].objectId == expected.diagnostics[i].objectId &&
              actual->diagnostics[i].field == expected.diagnostics[i].field &&
              actual->diagnostics[i].message == expected.diagnostics[i].message,
          "dependency invalidation produced incorrect diagnostics");
    }
    const auto actualX = actual->trajectories.at(kTestTrajectoryUuid)
                             .params.waypoints[0]
                             .pose.value->X()
                             .value();
    if (actualX != expectedX) {
      throw std::runtime_error(std::format(
          "dependent waypoint was not reevaluated: expected {}, got {}",
          expectedX, actualX));
    }
    bool shared = false;
    for (const auto& [id, trajectory] : before->trajectories) {
      if (id != kTestTrajectoryUuid &&
          actual->trajectories.find(id) == &trajectory) {
        shared = true;
        break;
      }
    }
    Require(shared, "unaffected trajectories were not reused");
  };

  auto candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("1 m"), 3,
                                    "3 m");
  compareFull(candidate, 6);
  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("other * 2"),
                                    9, "base * 2");
  compareFull(candidate, 4);
  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("0.02 s"), 6,
                                    "-1 s");
  compareFull(candidate, 4);
  Require(!store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "invalid dependent interval did not block generation");
  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("-1 s"), 4,
                                    "0.02 s");
  compareFull(candidate, 4);
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "corrected dependent interval remained invalid");

  auto globalDocument = MakeTestDocument();
  globalDocument.context.set_variable("customPose", wpi::math::Pose2d{});
  auto globalTrajectory = globalDocument.trajectories.at(kTestTrajectoryUuid);
  globalTrajectory.params.waypoints[0].pose.source = "customPose";
  globalDocument.trajectories =
      globalDocument.trajectories.set(kTestTrajectoryUuid, globalTrajectory);
  DocumentStore globalStore{globalDocument};
  Require(globalStore.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "direct context variable was not evaluated");
  auto renamed = *globalStore.Snapshot();
  renamed.variablesSource +=
      "\nnamespace customPose { distance: Length = 1 m; }\n";
  renamed.context = globalStore.Snapshot()->context;
  const auto full = evaluation::EvaluateDocument(renamed);
  globalStore.Commit(std::move(renamed));
  Require(!globalStore.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              globalStore.Snapshot()->diagnostics.size() ==
                  full.diagnostics.size() &&
              !full.diagnostics.empty() &&
              globalStore.Snapshot()->diagnostics.front().message ==
                  full.diagnostics.front().message,
          "namespace changes did not invalidate name resolution");
}

void TestDirtyTracking() {
  DocumentStore store{MakeTestDocument()};
  Require(
      store.IsProjectDirty() && store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "unsaved document was not dirty");
  auto saved = store.Serialize();
  auto formatted = saved;
  formatted.project = "\n " + formatted.project + "\n";
  formatted.trajectories.at(kTestTrajectoryUuid) =
      "\t" + formatted.trajectories.at(kTestTrajectoryUuid) + "\n";
  store.MarkSaved(formatted, {});
  Require(!store.IsProjectDirty() && !store.IsProjectDirty() &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "equivalent saved JSON was marked dirty");
  auto extra = formatted;
  auto projectJson = wpi::util::json::parse_or_throw(extra.project);
  projectJson["extra"] = true;
  extra.project = projectJson.to_string();
  store.MarkSaved(extra, {});
  Require(store.IsProjectDirty(), "unknown saved properties were ignored");
  store.MarkSaved(formatted, {});

  auto copy = store;
  auto copyCandidate = *copy.Snapshot();
  copyCandidate.project.name = "Copy";
  copy.Commit(std::move(copyCandidate));
  Require(copy.IsProjectDirty() && !store.IsProjectDirty(),
          "copied stores did not retain independent dirty results");

  auto candidate = *store.Snapshot();
  candidate.project.name = "Updated";
  auto trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Updated";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(candidate));
  Require(
      store.IsProjectDirty() && store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "changed document retained clean dirty-check results");
  Require(store.Undo() && !store.IsProjectDirty() &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "undo did not restore clean dirty-check results");
  Require(store.Redo() && store.IsProjectDirty() &&
              store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "redo did not restore dirty results");
  store.MarkSaved(saved, {});
  Require(
      store.IsProjectDirty() && store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "saving an older snapshot marked newer edits clean");
  saved = store.Serialize();
  store.MarkSaved(saved, {});
  Require(
      !store.IsProjectDirty() && !store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "saving the current snapshot did not clear dirty results");

  SaveResult failed;
  failed.projectError = "project write failed";
  failed.trajectoryErrors.emplace(kTestTrajectoryUuid,
                                  "trajectory write failed");
  store.MarkSaved(saved, failed);
  Require(
      store.IsProjectDirty() && store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "failed saves retained clean results");
  store.MarkSaved(saved, {});
  Require(
      !store.IsProjectDirty() && !store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "successful retry did not clear dirty results");

  store.MarkSaved(saved, {});
  std::atomic<bool> clean{true};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      for (int j = 0; j < 50; ++j) {
        if (store.IsProjectDirty() ||
            store.IsTrajectoryDirty(kTestTrajectoryUuid)) {
          clean.store(false, std::memory_order_relaxed);
        }
      }
    });
  }
  for (auto& reader : readers) {
    reader.join();
  }
  Require(clean.load(std::memory_order_relaxed),
          "concurrent dirty checks disagreed");

  auto invalid = saved;
  invalid.project = "not json";
  store.MarkSaved(invalid, {});
  Reject([&] { store.IsProjectDirty(); });
  Reject([&] { store.IsProjectDirty(); });
  invalid = saved;
  invalid.trajectories.at(kTestTrajectoryUuid) = "not json";
  store.MarkSaved(invalid, {});
  Reject([&] { store.IsTrajectoryDirty(kTestTrajectoryUuid); });
  Reject([&] { store.IsTrajectoryDirty(kTestTrajectoryUuid); });
  store.MarkSaved(saved, {});

  constexpr auto missingId = "00000000-0000-4000-8000-000000009001";
  Require(!store.IsTrajectoryDirty(missingId),
          "unknown trajectory was marked dirty");
  auto additional = saved;
  additional.trajectories.emplace(
      missingId, additional.trajectories.at(kTestTrajectoryUuid));
  store.MarkSaved(additional, {});
  Require(store.IsTrajectoryDirty(missingId),
          "saved trajectory absent from the snapshot was not dirty");
  failed = {};
  failed.trajectoryErrors.emplace(missingId, "write failed");
  store.MarkSaved(additional, failed);
  Require(!store.IsTrajectoryDirty(missingId),
          "failed trajectory save retained an outdated dirty result");

  candidate = *store.Snapshot();
  candidate.project.name = "Changed before reload";
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed before reload";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(candidate));
  Require(
      store.IsProjectDirty() && store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "reload fixture was not dirty");
  store.Reload(saved);
  Require(
      !store.IsProjectDirty() && !store.IsTrajectoryDirty(kTestTrajectoryUuid),
      "reload retained outdated dirty results");

  const auto revision = store.Revision();
  store.Commit(*store.Snapshot());
  store.Commit(*store.Snapshot());
  Require(store.Revision() == revision, "no-op commit changed the revision");
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  ++trajectory.version;
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  Reject([&] { store.Commit(candidate); });
  Require(store.Revision() == revision,
          "invalid trajectory changed the snapshot");

  auto invalidDocument = MakeTestDocument();
  auto invalidTrajectory = invalidDocument.trajectories.at(kTestTrajectoryUuid);
  ++invalidTrajectory.version;
  invalidDocument.trajectories =
      invalidDocument.trajectories.set(kTestTrajectoryUuid, invalidTrajectory);
  DocumentStore invalidStore{invalidDocument};
  Reject([&] { invalidStore.Commit(*invalidStore.Snapshot()); });
  Reject([&] { invalidStore.Commit(*invalidStore.Snapshot()); });
}

void TestFiles(const std::filesystem::path& buildDirectory) {
  const auto root = buildDirectory / "v4-persistence";
  std::filesystem::create_directories(root);
  const auto project = root / "project.chor";
  const auto variables = root / "variables.chex";
  const auto trajectory = root / "route.traj";
  DocumentFiles files{project, {{kTestTrajectoryUuid, trajectory}}, variables};
  WriteDocumentFileAtomically(variables, kConfigSource);
  DocumentStore store{MakeTestDocument()};
  Require(store.SaveFiles(files).Success() && !store.IsVariablesDirty(),
          "standalone variables were not saved");
  store.UpdateVariables("broken: Length = ;");
  Require(store.SaveFiles(files).Success() && !store.IsVariablesDirty(),
          "invalid variables draft could not be saved");
  DocumentStore reloaded{MakeTestDocument()};
  reloaded.ReloadFiles(files);
  Require(!reloaded.Snapshot()->variablesValid &&
              reloaded.Snapshot()->variablesSource == "broken: Length = ;",
          "reload lost the authoritative invalid draft");
  std::filesystem::remove(variables);
  const auto result = store.SaveFiles(files);
  Require(result.variablesError && !result.Success() &&
              store.IsVariablesDirty() && !std::filesystem::exists(variables),
          "missing variables file was silently recreated");
  Reject([&] { reloaded.ReloadFiles(files); });
  Reject([&] { ResolveVariablesFile(project, "../outside.chex"); });
  Reject([&] { ResolveVariablesFile(project, "wrong.txt"); });
  const auto outside = buildDirectory / "v4-outside";
  const auto link = root / "linked";
  std::filesystem::create_directories(outside);
  std::error_code error;
  std::filesystem::create_directory_symlink(outside, link, error);
  if (!error) {
    Reject([&] { ResolveVariablesFile(project, "linked/variables.chex"); });
    std::filesystem::remove(link);
  } else {
    std::cerr << "Directory symlink test unavailable: " << error.message()
              << '\n';
  }
  std::filesystem::remove(project);
  std::filesystem::remove(trajectory);
  std::filesystem::remove(root);
  std::filesystem::remove(outside);
}

void TestCodegen(const std::filesystem::path& buildDirectory) {
  DocumentStore store{MakeTestDocument()};
  const auto source =
      codegen::java::RenderVariables(*store.Snapshot(), "frc.robot");
  Require(source.find("Units.Meters.of(2.0)") != std::string::npos &&
              source.find("class config") != std::string::npos &&
              source.find("Units.NewtonMeters.per(Units.Amps)") !=
                  std::string::npos,
          "codegen did not use evaluated standalone declarations");

  auto document = *store.Snapshot();
  document.project.codegen = CodeGenConfig{};
  document.project.codegen->language = CodeGenLanguage::Java;
  const auto directory =
      "v4-codegen-" +
      std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count());
  Require(std::filesystem::create_directory(buildDirectory / directory),
          "could not create isolated codegen directory");
  document.project.codegen->root = directory;
  document.project.codegen->namespaceOverride = "frc.robot";
  codegen::WriteFiles(buildDirectory, document, {});

  document.project.codegen->language = CodeGenLanguage::Unspecified;
  Reject([&] { codegen::WriteFiles(buildDirectory, document, {}); });
  Require(std::filesystem::remove(buildDirectory / directory),
          "could not remove isolated codegen directory");
}

void TestStableCodegenOrdering() {
  auto document = MakeTestDocument();
  const std::pair<std::string, std::string> trajectoryInputs[] = {
      {"id-b", "Alpha"}, {"id-a", "Alpha"}, {"id-z", "Zulu"}};
  for (const auto& ordered : trajectoryInputs) {
    Trajectory trajectory;
    trajectory.uuid = ordered.first;
    trajectory.name = ordered.second;
    const auto id = trajectory.uuid;
    document.trajectories =
        document.trajectories.set(id, std::move(trajectory));
  }
  const auto trajectories = codegen::detail::OrderedTrajectories(document);
  Require(trajectories.size() == 4 && trajectories[0]->uuid == "id-a" &&
              trajectories[1]->uuid == "id-b" &&
              trajectories[2]->name == "Route" &&
              trajectories[3]->name == "Zulu",
          "trajectory codegen ordering was not stable by name and UUID");

  const auto evaluated = DocumentStore{MakeTestDocument()}.Snapshot();
  auto reversed = *evaluated;
  const auto expected = codegen::detail::OrderedVariables(reversed);
  std::vector<std::string> expectedIds;
  for (const auto* variable : expected) {
    expectedIds.push_back(variable->definition.id);
  }
  std::reverse(reversed.variables.begin(), reversed.variables.end());
  const auto actual = codegen::detail::OrderedVariables(reversed);
  Require(actual.size() == expectedIds.size(),
          "variable codegen ordering changed the variable count");
  for (std::size_t index = 0; index < actual.size(); ++index) {
    Require(actual[index]->definition.id == expectedIds[index],
            "variable codegen ordering depended on declaration order");
  }
}

void BenchmarkEvaluation() {
  auto document = MakeTestDocument();
  document.variablesSource += "\nextra: Length = 1 m;\n";
  const auto original = document.trajectories.at(kTestTrajectoryUuid);
  for (int index = 0; index < 100; ++index) {
    auto trajectory = original;
    trajectory.uuid = std::format("00000000-0000-4000-8001-{:012x}", index * 3);
    trajectory.params.waypoints[0].uuid =
        std::format("00000000-0000-4000-8001-{:012x}", index * 3 + 1);
    trajectory.params.waypoints[1].uuid =
        std::format("00000000-0000-4000-8001-{:012x}", index * 3 + 2);
    const auto id = trajectory.uuid;
    document.trajectories =
        document.trajectories.set(id, std::move(trajectory));
  }
  DocumentStore store{document};
  constexpr int iterations = 10;
  auto measure = [&](auto operation) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < iterations; ++i) {
      operation(i);
    }
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start)
               .count() /
           iterations;
  };
  const auto trajectoryMs = measure([&](int iteration) {
    auto candidate = *store.Snapshot();
    auto trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
    trajectory.name = std::to_string(iteration);
    const auto id = trajectory.uuid;
    candidate.trajectories =
        candidate.trajectories.set(id, std::move(trajectory));
    store.Commit(std::move(candidate));
  });
  const auto variablesMs = measure([&](int iteration) {
    store.UpdateVariables(std::string{kConfigSource} + "\nextra: Length = " +
                          std::to_string(iteration + 2) + " m;\n");
  });
  const auto revision = store.Revision();
  const auto noOpMs = measure([&](int) { store.Commit(*store.Snapshot()); });
  Require(store.Revision() == revision, "no-op benchmark changed the document");
  store.MarkSaved(store.Serialize(), {});
  std::size_t dirtyCount = 0;
  const auto dirtyMs = measure([&](int) {
    dirtyCount += store.IsProjectDirty();
    for (const auto& [id, trajectory] : store.Snapshot()->trajectories) {
      dirtyCount += store.IsTrajectoryDirty(id);
    }
  });
  Require(dirtyCount == 0, "freshly saved benchmark document is dirty");
  std::cout << "101 trajectories, mean over " << iterations
            << " commits: trajectory=" << trajectoryMs
            << " ms, variables=" << variablesMs << " ms, no-op=" << noOpMs
            << " ms, dirty-check sweep=" << dirtyMs << " ms\n";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 2 && std::string{argv[1]} == "--benchmark") {
      BenchmarkEvaluation();
      return 0;
    }
    if (argc == 2 && std::string{argv[1]} == "--incremental") {
      TestIncrementalEvaluation();
      TestVariableDependencyInvalidation();
      TestDirtyTracking();
      return 0;
    }
    Require(argc == 2, "expected build directory");
    TestPublicationAndDraftHistory();
    TestActiveInputsAndIdentity();
    TestIncrementalEvaluation();
    TestVariableDependencyInvalidation();
    TestFiles(std::filesystem::absolute(argv[1]));
    TestCodegen(std::filesystem::absolute(argv[1]));
    TestStableCodegenOrdering();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
