// Copyright (c) Choreo contributors

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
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
#include "choreo/document/history.hpp"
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

void TestCompactHistory() {
  auto document = MakeTestDocument();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  wpi::math::HolonomicSample sample;
  sample.velocity.vx = wpi::units::meters_per_second_t{0.0};
  TrajectoryOutput output;
  output.trajectory = wpi::math::HolonomicTrajectory{{sample}};
  trajectory.output = output;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  SnapshotHistory history{document, 2};
  const auto original = history.Snapshot();

  trajectory.name = "renamed";
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  history.Commit(document);
  const auto renamed = history.Snapshot();
  const auto undoPeek = history.UndoSnapshot();
  Require(undoPeek && undoPeek == history.UndoSnapshot() && history.Undo() &&
              history.Snapshot() == undoPeek &&
              history.Snapshot()->trajectories.at(kTestTrajectoryUuid).name ==
                  "Route" &&
              original->trajectories.at(kTestTrajectoryUuid).name == "Route",
          "local history did not restore an immutable snapshot");
  const auto redoPeek = history.RedoSnapshot();
  Require(redoPeek && history.Redo() && history.Snapshot() == redoPeek &&
              history.Snapshot()->trajectories.at(kTestTrajectoryUuid).name ==
                  "renamed",
          "redo did not use its peeked snapshot");

  sample.velocity.vx = wpi::units::meters_per_second_t{-0.0};
  trajectory.output->trajectory = wpi::math::HolonomicTrajectory{{sample}};
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  history.Commit(document);
  auto sampleBits = [](const Document& snapshot) {
    const auto& samples =
        std::get<std::optional<wpi::math::HolonomicTrajectory>>(
            snapshot.trajectories.at(kTestTrajectoryUuid).output->trajectory)
            ->Samples();
    return std::bit_cast<std::uint64_t>(samples.front().velocity.vx.value());
  };
  Require(
      history.Undo() &&
          sampleBits(*history.Snapshot()) ==
              std::bit_cast<std::uint64_t>(0.0) &&
          history.Redo() &&
          sampleBits(*history.Snapshot()) == std::bit_cast<std::uint64_t>(-0.0),
      "history lost an exact generated output change");

  auto removed = document;
  removed.trajectories = removed.trajectories.erase(kTestTrajectoryUuid);
  history.Commit(removed);
  Require(history.Undo() &&
              history.Snapshot()->trajectories.find(kTestTrajectoryUuid) &&
              history.Redo() && history.Snapshot()->trajectories.empty(),
          "history did not restore an added or removed trajectory");
  Require(history.Undo(), "history could not undo removal");
  auto branch = *history.Snapshot();
  branch.project.name = "branch";
  history.Commit(branch);
  Require(!history.CanRedo() && history.Undo() && history.Undo() &&
              !history.CanUndo() && renamed->project.name == "Test",
          "history limit, branching, or snapshot isolation failed");

  SnapshotHistory waypointHistory{MakeTestDocument()};
  auto edited = *waypointHistory.Snapshot();
  auto route = edited.trajectories.at(kTestTrajectoryUuid);
  route.params.waypoints.front().pose.source = "invalid draft";
  route.params.waypoints.front().pose.value =
      wpi::math::Pose2d{wpi::units::meter_t{-0.0}, wpi::units::meter_t{2},
                        wpi::math::Rotation2d{}};
  route.params.waypoints.front().split = true;
  edited.trajectories = edited.trajectories.set(route.uuid, route);
  waypointHistory.Commit(edited);
  Require(waypointHistory.Undo() && waypointHistory.Redo(),
          "waypoint history could not be traversed");
  const auto& restored = waypointHistory.Snapshot()
                             ->trajectories.at(kTestTrajectoryUuid)
                             .params.waypoints.front();
  Require(restored.pose.source == "invalid draft" && restored.split &&
              std::bit_cast<std::uint64_t>(restored.pose.value->X().value()) ==
                  std::bit_cast<std::uint64_t>(-0.0),
          "waypoint history did not restore exact edited fields");
  route.params.waypoints.pop_back();
  edited.trajectories = edited.trajectories.set(route.uuid, route);
  waypointHistory.Commit(edited);
  Require(waypointHistory.Undo() &&
              waypointHistory.Snapshot()
                      ->trajectories.at(kTestTrajectoryUuid)
                      .params.waypoints.size() == 2 &&
              waypointHistory.Redo() &&
              waypointHistory.Snapshot()
                      ->trajectories.at(kTestTrajectoryUuid)
                      .params.waypoints.size() == 1,
          "waypoint history did not restore a size change");
  auto independent = waypointHistory;
  Require(independent.Undo() && waypointHistory.Snapshot()
                                        ->trajectories.at(kTestTrajectoryUuid)
                                        .params.waypoints.size() == 1,
          "copied history did not remain independent");
}

void TestEvaluationHistory() {
  auto document = MakeTestDocument();
  document.variablesSource += "\ndelay: Time = 1 s;\nspeed: LinVel = 2 m/s;\n";
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.targetDt.source = "delay";
  constraints::Constraint constraint;
  constraint.uuid = kTestConstraintUuid;
  constraint.from = kTestWaypointUuid;
  constraint.data = constraints::MaxLinearVelocity{{"speed", std::nullopt}};
  trajectory.params.constraints.push_back(constraint);
  EventMarker marker;
  marker.uuid = kTestStartEventUuid;
  marker.name = "Marker";
  marker.from.target = kTestWaypointUuid;
  marker.from.offset.source = "delay";
  trajectory.events.push_back(marker);
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  DocumentStore store{document};
  const auto original = store.Snapshot();
  Require(original->CanGenerate(kTestTrajectoryUuid),
          "history evaluation fixture is invalid");
  const auto originalSerialized = store.Serialize();
  auto changed = document.variablesSource;
  changed.replace(changed.find("2 m;"), 4, "4 m;");
  changed.replace(changed.find("1 s;"), 4, "3 s;");
  changed.replace(changed.find("2 m/s;"), 6, "5 m/s;");
  store.UpdateVariables(changed);
  const auto updated = store.Snapshot();
  const auto updatedSerialized = store.Serialize();
  Require(updatedSerialized.trajectories != originalSerialized.trajectories,
          "variable edits did not reevaluate trajectory values");
  const auto undoPeek = store.UndoSnapshot();
  Require(
      undoPeek && store.Undo() && store.Snapshot() == undoPeek &&
          store.Serialize().trajectories == originalSerialized.trajectories &&
          store.Snapshot()->context.evaluate("length").value() == 2 &&
          store.Redo() &&
          store.Serialize().trajectories == updatedSerialized.trajectories &&
          updated->context.evaluate("length").value() == 4,
      "evaluation history lost cached values or published context");

  store.UpdateVariables(changed + "\nbroken: Length = missing;\n");
  const auto invalid = store.Snapshot();
  const auto invalidSerialized = store.Serialize();
  Require(
      !invalid->variablesValid && store.Undo() &&
          store.Snapshot()->variablesValid && store.Redo() &&
          !store.Snapshot()->variablesValid &&
          store.Serialize().trajectories == invalidSerialized.trajectories &&
          store.Snapshot()->diagnostics.size() == invalid->diagnostics.size() &&
          store.Snapshot()->context.evaluate("length").value() == 4,
      "history lost an invalid draft or stale evaluated values");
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
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  constraints::Constraint constraint;
  constraint.uuid = kTestConstraintUuid;
  constraint.from = kTestWaypointUuid;
  constraint.data = constraints::MaxLinearVelocity{{"2 m/s", std::nullopt}};
  trajectory.params.constraints.push_back(constraint);
  EventMarker marker;
  marker.uuid = kTestStartEventUuid;
  marker.name = "Marker";
  marker.from.target = kTestWaypointUuid;
  marker.from.offset.source = "0.1 s";
  trajectory.events.push_back(marker);
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);

  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Reused expressions";
  trajectory.params.waypoints.front().pose.value = wpi::math::Pose2d{
      wpi::units::meter_t{99}, wpi::units::meter_t{0}, wpi::math::Rotation2d{}};
  std::get<constraints::MaxLinearVelocity>(
      trajectory.params.constraints.front().data)
      .max.value = dimension::LinearVelocity::Value{99};
  trajectory.events.front().from.offset.value = dimension::Time::Value{99};
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);

  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.constraints.front().from = kTestStartEventUuid;
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);
  Require(!store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "changed constraint reference did not invalidate generation");
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Invalid constraint renamed";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.constraints.front().from = kTestWaypointUuid;
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  compareFull(candidate);
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "fixed constraint retained stale diagnostics");

  candidate = *store.Snapshot();
  auto invalidTrajectory = candidate.trajectories.at(secondId);
  invalidTrajectory.name = "Invalid expression renamed";
  candidate.trajectories =
      candidate.trajectories.set(secondId, invalidTrajectory);
  compareFull(candidate);
  Require(!store.Snapshot()->CanGenerate(secondId),
          "editing invalid trajectory lost its diagnostics");

  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  invalidTrajectory = candidate.trajectories.at(secondId);
  std::swap(trajectory.params.waypoints.back().uuid,
            invalidTrajectory.params.waypoints.back().uuid);
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory)
          .set(secondId, invalidTrajectory);
  compareFull(candidate);
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  invalidTrajectory = candidate.trajectories.at(secondId);
  std::swap(trajectory.params.waypoints.back().uuid,
            invalidTrajectory.params.waypoints.back().uuid);
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory)
          .set(secondId, invalidTrajectory);
  compareFull(candidate);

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
  candidate = *store.Snapshot();
  candidate.project.uuid = kTestWaypointUuid;
  Reject([&] { store.Commit(candidate); });
  candidate = *store.Snapshot();
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints.back().uuid =
      trajectory.params.waypoints.front().uuid;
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
  auto removed = *globalStore.Snapshot();
  removed.variablesSource = kConfigSource;
  const auto expected = evaluation::EvaluateDocument(removed);
  globalStore.Commit(std::move(removed));
  Require(!globalStore.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              globalStore.Snapshot()->diagnostics.size() ==
                  expected.diagnostics.size() &&
              !expected.diagnostics.empty() &&
              globalStore.Snapshot()->diagnostics.front().message ==
                  expected.diagnostics.front().message,
          "removed namespace resurrected a shadowed direct global");

  auto configDocument = MakeTestDocument();
  configDocument.variablesSource =
      "externalMass: Mass = 5 kg;\n"
      "intermediateMass: Mass = externalMass;\n" +
      configDocument.variablesSource;
  const auto mass = configDocument.variablesSource.find("mass: Mass = 5 kg;");
  configDocument.variablesSource.replace(
      mass, std::string{"mass: Mass = 5 kg;"}.size(),
      "mass: Mass = intermediateMass;");
  DocumentStore configStore{configDocument};
  auto source = configStore.Snapshot()->variablesSource;
  source.replace(source.find("externalMass: Mass = 5 kg;"),
                 std::string{"externalMass: Mass = 5 kg;"}.size(),
                 "externalMass: Mass = 7 kg;");
  configStore.UpdateVariables(source);
  Require(configStore.Snapshot()->configValid &&
              configStore.Snapshot()->project.config->mass.value() == 7,
          "config did not update after a transitive variable edit");
  source.replace(source.find("externalMass: Mass = 7 kg;"),
                 std::string{"externalMass: Mass = 7 kg;"}.size(),
                 "externalMass: Mass = -1 kg;");
  configStore.UpdateVariables(source);
  Require(!configStore.Snapshot()->configValid &&
              configStore.Snapshot()->project.config->mass.value() == 7,
          "invalid dependent config did not retain the last valid cache");

  DocumentStore historyStore{MakeTestDocument()};
  auto historySource = historyStore.Snapshot()->variablesSource;
  historySource.replace(historySource.find("2 m"), 3, "3 m");
  historyStore.UpdateVariables(historySource);
  historySource.replace(historySource.find("3 m"), 3, "4 m");
  historyStore.UpdateVariables(historySource);
  Require(historyStore.Undo(), "variable edit was not undoable");
  historySource.replace(historySource.find("4 m"), 3, "5 m");
  historyStore.UpdateVariables(historySource);
  Require(historyStore.Snapshot()->variablesValid && !historyStore.CanRedo() &&
              historyStore.Snapshot()->context.evaluate("length").value() == 5,
          "editing an undone snapshot reused the wrong variable context");
}

void TestDirtyTracking() {
  DocumentStore store{MakeTestDocument()};
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "unsaved document was not dirty");
  auto saved = store.Serialize();
  auto formatted = saved;
  formatted.project = "\n " + formatted.project + "\n";
  formatted.trajectories.at(kTestTrajectoryUuid) =
      "\t" + formatted.trajectories.at(kTestTrajectoryUuid) + "\n";
  store.MarkSaved(formatted, {});
  Require(!store.IsProjectDirty() && !store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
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
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "changed document retained clean dirty-check results");
  Require(store.Undo() && !store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "undo did not restore clean dirty-check results");
  Require(store.Redo() && store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "redo did not restore dirty results");
  store.MarkSaved(saved, {});
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "saving an older snapshot marked newer edits clean");
  saved = store.Serialize();
  store.MarkSaved(saved, {});
  Require(!store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "saving the current snapshot did not clear dirty results");

  SaveResult failed;
  failed.projectError = "project write failed";
  failed.trajectoryErrors.emplace(kTestTrajectoryUuid,
                                  "trajectory write failed");
  store.MarkSaved(saved, failed);
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "failed saves retained clean results");
  store.MarkSaved(saved, {});
  Require(!store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "successful retry did not clear dirty results");

  store.MarkSaved(saved, {});
  std::atomic<bool> clean{true};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      for (int j = 0; j < 50; ++j) {
        if (store.IsProjectDirty() ||
            store.IsTrajectoryFileDirty(kTestTrajectoryUuid)) {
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
  Reject([&] { store.IsTrajectoryFileDirty(kTestTrajectoryUuid); });
  Reject([&] { store.IsTrajectoryFileDirty(kTestTrajectoryUuid); });
  store.MarkSaved(saved, {});

  constexpr auto missingId = "00000000-0000-4000-8000-000000009001";
  Require(!store.IsTrajectoryFileDirty(missingId),
          "unknown trajectory was marked dirty");
  auto additional = saved;
  additional.trajectories.emplace(
      missingId, additional.trajectories.at(kTestTrajectoryUuid));
  store.MarkSaved(additional, {});
  Require(store.IsTrajectoryFileDirty(missingId),
          "saved trajectory absent from the snapshot was not dirty");
  failed = {};
  failed.trajectoryErrors.emplace(missingId, "write failed");
  store.MarkSaved(additional, failed);
  Require(!store.IsTrajectoryFileDirty(missingId),
          "failed trajectory save retained an outdated dirty result");

  candidate = *store.Snapshot();
  candidate.project.name = "Changed before reload";
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed before reload";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(candidate));
  Require(store.IsProjectDirty() &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "reload fixture was not dirty");
  store.Reload(saved);
  Require(!store.IsProjectDirty() &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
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

void TestTrajectoryParameterDirtyTracking() {
  DocumentStore initial{MakeTestDocument()};
  auto document = *initial.Snapshot();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  auto check = [&](bool dirty, const char* message) {
    document.trajectories =
        document.trajectories.set(kTestTrajectoryUuid, trajectory);
    Require(document.AreTrajectoryParametersDirty(kTestTrajectoryUuid) == dirty,
            message);
  };
  check(true, "missing generation snapshot was not dirty");
  trajectory.snapshot = trajectory.params;
  const auto baseline = trajectory;
  check(false, "identical generation parameters were dirty");
  trajectory.name = "Renamed";
  trajectory.params.waypoints.front().pose.source = "equivalent spelling";
  trajectory.params.waypoints.front().intervals = 42;
  trajectory.params.waypoints.front().split = true;
  trajectory.params.waypoints.back().overrideIntervals = true;
  trajectory.params.waypoints.back().split = true;
  check(false, "non-effective parameter edits were dirty");
  trajectory = baseline;
  trajectory.params.waypoints.front().pose.value =
      wpi::math::Pose2d{wpi::units::meter_t{2.0000000001},
                        wpi::units::meter_t{0}, wpi::math::Rotation2d{}};
  check(true, "small pose change was ignored");
  trajectory = baseline;
  trajectory.params.waypoints.front().pose.value.reset();
  check(true, "missing evaluated pose was treated as clean");
  trajectory = baseline;
  trajectory.params.targetDt.value = dimension::Time::Value{0.03};
  check(true, "automatic interval target change was ignored");
  trajectory.params.waypoints.front().overrideIntervals = true;
  trajectory.snapshot->waypoints.front().overrideIntervals = true;
  check(false, "target time affected a fully manual trajectory");
  ++trajectory.params.waypoints.front().intervals;
  check(true, "manual interval change was ignored");

  trajectory = baseline;
  constraints::Constraint constraint;
  constraint.uuid = kTestConstraintUuid;
  constraint.from = WaypointBoundary::First;
  constraint.to = WaypointBoundary::Last;
  constraint.data = constraints::MaxLinearVelocity{
      {"2 m/s", dimension::LinearVelocity::Value{2}}};
  trajectory.params.constraints.push_back(constraint);
  trajectory.snapshot->constraints.push_back(constraint);
  trajectory.params.constraints.front().from = kTestEndWaypointUuid;
  trajectory.params.constraints.front().to = kTestWaypointUuid;
  check(false, "equivalent reversed constraint scope was dirty");
  std::get<constraints::MaxLinearVelocity>(
      trajectory.params.constraints.front().data)
      .max.value = dimension::LinearVelocity::Value{2.0000000001};
  check(true, "small constraint value change was ignored");
  trajectory.params.constraints.front().enabled = false;
  trajectory.snapshot->constraints.front().enabled = false;
  check(false, "disabled constraint affected parameter comparison");
  trajectory.params.constraints.front().enabled = true;
  check(true, "enabled constraint change was ignored");

  trajectory = baseline;
  constraint.from = WaypointBoundary::First;
  constraint.to.reset();
  constraint.data =
      constraints::PointAt{{"Translation(1 m, 2 m)",
                            wpi::math::Translation2d{wpi::units::meter_t{1},
                                                     wpi::units::meter_t{2}}},
                           {"0.1 rad", dimension::Angle::Value{0.1}},
                           {"0 rad", wpi::math::Rotation2d{}}};
  trajectory.params.constraints = {constraint};
  trajectory.snapshot->constraints = {constraint};
  check(false, "identical point-at constraint was dirty");
  std::get<constraints::PointAt>(trajectory.params.constraints.front().data)
      .target.value = wpi::math::Translation2d{
      wpi::units::meter_t{1.0000000001}, wpi::units::meter_t{2}};
  check(true, "small point-at target change was ignored");
  trajectory.params.constraints = trajectory.snapshot->constraints;
  trajectory.params.constraints.front().from = "missing";
  check(true, "unresolved constraint scope was treated as clean");
  trajectory.params.constraints = trajectory.snapshot->constraints;
  std::get<constraints::PointAt>(trajectory.params.constraints.front().data)
      .heading.value = wpi::math::Rotation2d{wpi::units::radian_t{0.1}};
  check(true, "point-at heading change was ignored");

  const std::vector<constraints::ConstraintData> constraintTypes{
      constraints::MaxAngularVelocity{
          {"1 rad/s", dimension::AngularVelocity::Value{1}}},
      constraints::MaxLinearAcceleration{
          {"1 m/s^2", dimension::LinearAcceleration::Value{1}}},
      constraints::HeadingConstraint{{"0 rad", wpi::math::Rotation2d{}},
                                     {"0.1 rad", dimension::Angle::Value{0.1}}},
      constraints::StopPoint{}};
  for (const auto& data : constraintTypes) {
    trajectory.params.constraints.front().data = data;
    trajectory.snapshot->constraints.front().data = data;
    check(false, "identical active constraint was dirty");
  }
  trajectory.params.constraints.front().data = constraintTypes.front();
  check(true, "constraint type change was ignored");

  trajectory = baseline;
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, trajectory);
  DocumentStore store{document};
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "generation and saved-file dirty states were not independent");
  store.MarkSaved(store.Serialize(), {});
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "saving changed generation parameter state");
  auto edited = *store.Snapshot();
  auto equivalent = edited.trajectories.at(kTestTrajectoryUuid);
  equivalent.params.waypoints.front().pose.source = "Pose(200 cm, 0 m, 0 rad)";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, equivalent);
  store.Commit(std::move(edited));
  Require(store.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              store.IsTrajectoryFileDirty(kTestTrajectoryUuid),
          "equivalent expression changed generation parameter state");
  edited = *store.Snapshot();
  equivalent = edited.trajectories.at(kTestTrajectoryUuid);
  equivalent.params.waypoints.front().pose.source = "invalid";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, equivalent);
  store.Commit(std::move(edited));
  Require(!store.Snapshot()->CanGenerate(kTestTrajectoryUuid) &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "parameter comparison unexpectedly validated an expression draft");
  auto saved = store.Serialize();
  saved.trajectories.at(kTestTrajectoryUuid) = "not json";
  store.MarkSaved(saved, {});
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "generation parameter check parsed saved JSON");
  Reject([&] { store.IsTrajectoryFileDirty(kTestTrajectoryUuid); });
  Reject([&] { store.IsTrajectoryDirty("missing"); });
}

void TestTrajectoryConfigDirtyTracking() {
  DocumentStore store{MakeTestDocument()};
  Require(store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "missing generation config was treated as clean");

  auto document = *store.Snapshot();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  trajectory.snapshot = trajectory.params;
  trajectory.config = document.project.config;
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(document);
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              !store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "matching generation inputs were dirty");

  auto generated = store.Snapshot()->trajectories.at(kTestTrajectoryUuid);
  wpi::math::DifferentialSample start;
  auto end = start;
  end.time = wpi::units::second_t{1};
  generated.output = TrajectoryOutput{};
  generated.output->waypoints = {wpi::units::second_t{0},
                                 wpi::units::second_t{1}};
  generated.output->intervals = {1};
  generated.output->splits = {0};
  generated.output->trajectory =
      std::optional<wpi::math::DifferentialTrajectory>{
          wpi::math::DifferentialTrajectory{std::vector{start, end}}};
  auto mismatched = generated;
  mismatched.config->mass = wpi::units::kilogram_t{6};
  bool rejectedConfig = false;
  try {
    store.CommitGeneratedTrajectory(mismatched, store.Revision());
  } catch (const std::invalid_argument& error) {
    rejectedConfig = std::string{error.what()} ==
                     "generated trajectory does not match inputs";
  }
  Require(rejectedConfig, "generated trajectory accepted a mismatched config");
  store.CommitGeneratedTrajectory(std::move(generated), store.Revision());
  Require(!store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "accepted generated trajectory did not remain clean");

  auto edited = *store.Snapshot();
  trajectory = edited.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints.front().pose.source = "Pose(4 m, 0 m, 0 rad)";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(edited));
  Require(store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "parameter change was not independent of config changes");
  Require(store.Undo(), "parameter edit could not be undone");

  edited = *store.Snapshot();
  trajectory = edited.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints.front().pose.source = "invalid";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(edited));
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid) &&
              !store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "invalid trajectory draft appeared ready for generation");
  Require(store.Undo(), "invalid trajectory edit could not be undone");

  auto source = store.Snapshot()->variablesSource;
  source.replace(source.find("5 kg"), 4, "7 kg");
  store.UpdateVariables(source);
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid) &&
              store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "config change did not mark generation inputs dirty");
  Require(store.Undo() && !store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              !store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "undo did not restore clean config inputs");
  Require(store.Redo() && store.IsTrajectoryConfigDirty(kTestTrajectoryUuid),
          "redo did not restore dirty config inputs");

  source.replace(source.find("7 kg"), 4, "(5 kg)");
  store.UpdateVariables(source);
  Require(!store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              !store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "equivalent evaluated config was dirty");

  source.replace(source.find("(5 kg)"), 6, "-5 kg");
  store.UpdateVariables(source);
  Require(!store.Snapshot()->configValid &&
              store.Snapshot()->project.config->mass.value() == 5 &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid) &&
              !store.Snapshot()->CanGenerate(kTestTrajectoryUuid),
          "invalid config reused a stale clean result");
  source.replace(source.find("-5 kg"), 5, "missing");
  store.UpdateVariables(source);
  Require(!store.Snapshot()->variablesValid &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "invalid variables reused a stale clean config");

  document = *store.Snapshot();
  document.variablesValid = true;
  document.configValid = true;
  document.project.config.reset();
  Require(document.IsTrajectoryConfigDirty(kTestTrajectoryUuid),
          "missing current config was treated as clean");
  Reject([&] { store.IsTrajectoryConfigDirty("missing"); });
  Reject([&] { store.AreTrajectoryGenerationInputsDirty("missing"); });
}

void TestRobotConfigComparison() {
  DocumentStore store{MakeTestDocument()};
  auto document = *store.Snapshot();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  const auto baseline = *document.project.config;
  trajectory.config = baseline;
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, trajectory);

  using Mutator = void (*)(RobotConfig&);
  const std::vector<Mutator> mutations{
      [](auto& c) { c.mass = wpi::units::kilogram_t{6}; },
      [](auto& c) { c.inertia = wpi::units::kilogram_square_meter_t{4}; },
      [](auto& c) { c.gearing = 7; },
      [](auto& c) { c.radius = wpi::units::meter_t{0.06}; },
      [](auto& c) { c.cof = 1.1; },
      [](auto& c) {
        c.wheels.differential->trackwidth = wpi::units::meter_t{0.6};
      },
      [](auto& c) {
        auto vertices = c.bumpers.vertices();
        vertices[1] = wpi::math::Translation2d{wpi::units::meter_t{2},
                                               wpi::units::meter_t{0}};
        c.bumpers = wpi::math::Polygon2d{std::move(vertices)};
      },
      [](auto& c) { c.motor.freeSpeed = wpi::units::radians_per_second_t{7}; },
      [](auto& c) { c.motor.stallTorque = wpi::units::newton_meter_t{2}; },
      [](auto& c) { c.motor.kT = dimension::TorqueConstant::Value{0.03}; },
      [](auto& c) { c.motor.kV = dimension::BackEmfConstant::Value{0.03}; },
      [](auto& c) { c.motor.supplyLimit = wpi::units::ampere_t{41}; },
      [](auto& c) { c.motor.statorLimit = wpi::units::ampere_t{61}; }};
  for (const auto mutate : mutations) {
    auto changed = baseline;
    mutate(changed);
    document.project.config = changed;
    Require(document.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
                wpi::util::json{baseline} != wpi::util::json{changed},
            "changed robot config field was ignored");
  }
  document.project.config = baseline;
  Require(!document.IsTrajectoryConfigDirty(kTestTrajectoryUuid),
          "identical robot configs differed");

  auto swerve = baseline;
  swerve.driveType = DriveType::Swerve;
  swerve.wheels.differential.reset();
  swerve.wheels.swerve = SwerveWheels{baseline.bumpers};
  auto changed = swerve;
  auto vertices = changed.wheels.swerve->positions.vertices();
  vertices[1] =
      wpi::math::Translation2d{wpi::units::meter_t{2}, wpi::units::meter_t{0}};
  changed.wheels.swerve->positions = wpi::math::Polygon2d{std::move(vertices)};
  Require(swerve == swerve && swerve != changed && baseline != swerve,
          "swerve wheel changes were ignored");

  auto mecanum = baseline;
  mecanum.driveType = DriveType::Mecanum;
  mecanum.wheels.differential.reset();
  mecanum.wheels.mecanum = MecanumWheels{wpi::math::Rectangle2d{
      wpi::math::Pose2d{}, wpi::units::meter_t{1}, wpi::units::meter_t{2}}};
  changed = mecanum;
  const std::vector<wpi::math::Rectangle2d> rectangles{
      {wpi::math::Pose2d{wpi::units::meter_t{1}, wpi::units::meter_t{0},
                         wpi::math::Rotation2d{}},
       wpi::units::meter_t{1}, wpi::units::meter_t{2}},
      {wpi::math::Pose2d{wpi::units::meter_t{0}, wpi::units::meter_t{1},
                         wpi::math::Rotation2d{}},
       wpi::units::meter_t{1}, wpi::units::meter_t{2}},
      {wpi::math::Pose2d{wpi::units::meter_t{0}, wpi::units::meter_t{0},
                         wpi::math::Rotation2d{wpi::units::radian_t{0.1}}},
       wpi::units::meter_t{1}, wpi::units::meter_t{2}},
      {wpi::math::Pose2d{}, wpi::units::meter_t{3}, wpi::units::meter_t{2}},
      {wpi::math::Pose2d{}, wpi::units::meter_t{1}, wpi::units::meter_t{3}}};
  for (const auto& rectangle : rectangles) {
    changed.wheels.mecanum->positions = rectangle;
    Require(mecanum != changed, "mecanum wheel changes were ignored");
  }
  Require(mecanum == mecanum && swerve != mecanum,
          "wheel kinds compared incorrectly");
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
  const auto serializeMs = measure([&](int) {
    Require(store.Serialize().trajectories.size() == 101,
            "serialized benchmark lost trajectories");
  });
  store.MarkSaved(store.Serialize(), {});
  std::size_t dirtyCount = 0;
  const auto dirtyMs = measure([&](int) {
    dirtyCount += store.IsProjectDirty();
    for (const auto& [id, trajectory] : store.Snapshot()->trajectories) {
      dirtyCount += store.IsTrajectoryFileDirty(id);
    }
  });
  Require(dirtyCount == 0, "freshly saved benchmark document is dirty");
  auto generated = *store.Snapshot();
  for (const auto& [id, trajectory] : store.Snapshot()->trajectories) {
    auto withSnapshot = trajectory;
    withSnapshot.snapshot = withSnapshot.params;
    generated.trajectories =
        generated.trajectories.set(id, std::move(withSnapshot));
  }
  const auto parametersMs = measure([&](int) {
    for (const auto& [id, trajectory] : generated.trajectories) {
      dirtyCount += generated.AreTrajectoryParametersDirty(id);
    }
  });
  Require(dirtyCount == 0, "matching benchmark parameters are dirty");
  std::cout << "101 trajectories, mean over " << iterations
            << " commits: trajectory=" << trajectoryMs
            << " ms, variables=" << variablesMs << " ms, no-op=" << noOpMs
            << " ms, serialization=" << serializeMs
            << " ms, file-dirty sweep=" << dirtyMs
            << " ms, parameter-dirty sweep=" << parametersMs << " ms\n";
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
      TestTrajectoryParameterDirtyTracking();
      TestTrajectoryConfigDirtyTracking();
      TestRobotConfigComparison();
      return 0;
    }
    Require(argc == 2, "expected build directory");
    TestCompactHistory();
    TestEvaluationHistory();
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
