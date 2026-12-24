// Copyright (c) Choreo contributors

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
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
#include "choreo/document/document_workspace.hpp"
#include "choreo/document/evaluation.hpp"
#include "choreo/document/generation_queries.hpp"
#include "choreo/document/history.hpp"
#include "choreo/document/robot_metrics.hpp"
#include "document_test_fixture.hpp"

namespace {

using namespace choreo::document;
using namespace choreo::document::persistence;
using choreo::document::history::SnapshotHistory;
using choreo::document::session::DocumentStore;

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
  struct TestHistory {
    std::shared_ptr<const Document> snapshot;
    SnapshotHistory history;

    explicit TestHistory(Document initial, std::size_t limit = 100)
        : snapshot{std::make_shared<const Document>(std::move(initial))},
          history{snapshot, limit} {}

    std::shared_ptr<const Document> Snapshot() const { return snapshot; }
    bool CanUndo() const { return history.CanUndo(); }
    bool CanRedo() const { return history.CanRedo(); }
    std::shared_ptr<const Document> UndoSnapshot() const {
      return history.UndoSnapshot(snapshot);
    }
    std::shared_ptr<const Document> RedoSnapshot() const {
      return history.RedoSnapshot(snapshot);
    }
    void Commit(Document document) {
      auto next = std::make_shared<const Document>(std::move(document));
      history.Record(snapshot, next);
      snapshot = std::move(next);
    }
    bool Undo() {
      auto previous = history.Undo(snapshot);
      if (!previous) {
        return false;
      }
      snapshot = std::move(previous);
      return true;
    }
    bool Redo() {
      auto next = history.Redo(snapshot);
      if (!next) {
        return false;
      }
      snapshot = std::move(next);
      return true;
    }
  };

  auto document = MakeTestDocument();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  wpi::math::HolonomicSample sample;
  sample.velocity.vx = wpi::units::meters_per_second_t{0.0};
  TrajectoryOutput output;
  output.trajectory = wpi::math::HolonomicTrajectory{{sample}};
  trajectory.output = output;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  TestHistory history{document, 2};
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

  TestHistory waypointHistory{MakeTestDocument()};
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

  auto current = std::make_shared<const Document>(MakeTestDocument());
  SnapshotHistory transitions{current};
  auto changed = std::make_shared<const Document>(*current);
  transitions.Record(current, changed);
  Reject([&] { transitions.Undo(current); });
  Reject([&] { transitions.Record(changed, nullptr); });
  const auto preview = transitions.UndoSnapshot(changed);
  Require(preview && transitions.Undo(changed) == preview,
          "history did not return the previewed immutable snapshot");
  Require(current->project.name == "Test" && changed->project.name == "Test",
          "history changed an input snapshot");

  SnapshotHistory disabled{current, 0};
  disabled.Record(current, changed);
  Require(!disabled.CanUndo() && !disabled.Undo(changed),
          "zero-limit history retained a transition");

  std::weak_ptr<const Document> observed;
  {
    auto initial = std::make_shared<const Document>(MakeTestDocument());
    observed = initial;
    SnapshotHistory nonOwning{initial};
    initial.reset();
    Require(observed.expired(), "history retained its current snapshot");
  }
}

void TestComponentBoundaries() {
  const auto input = MakeTestDocument();
  const auto before = SerializeDocument(input);
  const auto evaluated = evaluation::EvaluateDocument(input);
  const auto after = SerializeDocument(input);
  Require(before.project == after.project &&
              before.trajectories == after.trajectories &&
              before.variables == after.variables &&
              !input.evaluation.variablesValid &&
              evaluated.evaluation.variablesValid,
          "evaluation modified its input document");

  auto draft = evaluated;
  draft.variablesSource += "\nbroken: Length = missing;\n";
  draft.evaluation.context = {};
  const auto invalidDraft =
      evaluation::EvaluateDocumentIncremental(draft, evaluated);
  Require(!invalidDraft.evaluation.variablesValid &&
              invalidDraft.evaluation.context.evaluate("length").value() ==
                  evaluated.evaluation.context.evaluate("length").value() &&
              draft.evaluation.variablesValid,
          "incremental evaluation did not retain the prior valid context");

  const auto restored = DeserializeDocument(SerializeDocument(evaluated));
  const auto restoredFiles = SerializeDocument(restored);
  const auto evaluatedFiles = SerializeDocument(evaluated);
  Require(restoredFiles.project == evaluatedFiles.project &&
              restoredFiles.trajectories == evaluatedFiles.trajectories &&
              restoredFiles.variables == evaluatedFiles.variables,
          "deserialization did not preserve files independently of evaluation");
  DocumentStore restoredStore{restored};
  Require(restoredStore.Snapshot()->evaluation.variablesValid,
          "persisted content did not evaluate in a new session");
  auto invalid = before;
  auto trajectory = invalid.trajectories.extract(kTestTrajectoryUuid);
  trajectory.key() = "different";
  invalid.trajectories.insert(std::move(trajectory));
  Reject([&] { DeserializeDocument(invalid); });

  DocumentStore store{input};
  const auto snapshot = store.Snapshot();
  const auto revision = store.Revision();
  const auto undo = store.CanUndo();
  static_cast<void>(queries::CanGenerate(*snapshot, kTestTrajectoryUuid));
  static_cast<void>(queries::AreTrajectoryGenerationInputsDirty(
      *snapshot, kTestTrajectoryUuid));
  Require(store.Snapshot() == snapshot && store.Revision() == revision &&
              store.CanUndo() == undo,
          "read-only queries changed the published session");
  DocumentContent content = *snapshot;
  content.variablesSource += "\nbroken: Length = missing;\n";
  store.Commit(content, revision);
  const auto invalidSnapshot = store.Snapshot();
  Reject([&] { store.Commit(content, revision); });
  Require(
      !invalidSnapshot->evaluation.variablesValid &&
          store.Snapshot() == invalidSnapshot &&
          store.Revision() == revision + 1 && store.Undo() &&
          store.Snapshot()->evaluation.variablesValid &&
          content.variablesSource.ends_with("broken: Length = missing;\n"),
      "content-only commit did not preserve revision or evaluation history");

  auto prepared = store.PrepareReload(*store.Snapshot());
  store.UpdateVariables(store.Snapshot()->variablesSource + "\n");
  const auto current = store.Snapshot();
  Reject([&] { store.Reload(std::move(prepared)); });
  Require(store.Snapshot() == current,
          "stale prepared reload changed the session");
  DocumentStore other{input};
  auto foreign = other.PrepareReload(*other.Snapshot());
  Reject([&] { store.Reload(std::move(foreign)); });
  Require(store.Snapshot() == current,
          "another session's prepared reload was accepted");
  DocumentStore assigned{input};
  auto replaced = assigned.PrepareReload(*assigned.Snapshot());
  assigned = other;
  const auto assignedSnapshot = assigned.Snapshot();
  Reject([&] { assigned.Reload(std::move(replaced)); });
  Require(
      assigned.Snapshot() == assignedSnapshot,
      "prepared reload survived replacing the session at the same revision");
}

void TestSessionPublication() {
  DocumentStore store{MakeTestDocument()};
  const auto source = store.Snapshot()->variablesSource;
  std::vector<std::pair<std::uint64_t, std::string>> observed;
  store.Subscribe([&](const std::shared_ptr<const Document>& snapshot,
                      std::uint64_t revision) {
    if (revision == 1) {
      store.UpdateVariables(snapshot->variablesSource + "\n");
    }
  });
  store.Subscribe([&](const std::shared_ptr<const Document>& snapshot,
                      std::uint64_t revision) {
    observed.emplace_back(revision, snapshot->variablesSource);
  });

  store.UpdateVariables(source + "\n");
  Require(observed.size() == 2 && observed[0].first == 1 &&
              observed[0].second == source + "\n" && observed[1].first == 2 &&
              observed[1].second == source + "\n\n",
          "reentrant publication lost snapshot or revision order");
  store.Commit(*store.Snapshot());
  Require(store.Revision() == 2 && observed.size() == 2,
          "no-op commit published a notification");
  Require(store.Undo() && store.Redo(), "history could not publish snapshots");
  store.Reload(*store.Snapshot());
  Require(store.Revision() == 5 && observed.size() == 5 &&
              observed[2].first == 3 && observed[3].first == 4 &&
              observed[4].first == 5 && store.TakeNotificationErrors().empty(),
          "session transitions did not publish exactly once");
}

void TestConstraintEvaluationHistory() {
  const auto makeDocument = [](double value) {
    auto document = MakeTestDocument();
    auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
    const wpi::math::Rotation2d rotation{wpi::units::radian_t{value}};
    const wpi::math::Translation2d target{wpi::units::meter_t{value},
                                          wpi::units::meter_t{0}};
    const std::optional<dimension::AngularVelocity::Value> angular =
        value == 1 ? std::optional{dimension::AngularVelocity::Value{value}}
                   : std::nullopt;
    const std::optional<wpi::math::Translation2d> targetValue =
        value == 1 ? std::nullopt : std::optional{target};
    const std::vector<constraints::ConstraintData> values{
        constraints::MaxLinearVelocity{
            {"speed", dimension::LinearVelocity::Value{value}}},
        constraints::MaxAngularVelocity{{"spin", angular}},
        constraints::HeadingConstraint{
            {"heading", rotation},
            {"tolerance", dimension::Angle::Value{value}}},
        constraints::MaxLinearAcceleration{
            {"acceleration", dimension::LinearAcceleration::Value{value}}},
        constraints::StopPoint{},
        constraints::PointAt{{"target", targetValue},
                             {"tolerance", dimension::Angle::Value{value}},
                             {"heading", rotation}}};
    for (std::size_t i = 0; i < values.size(); ++i) {
      constraints::Constraint constraint;
      constraint.uuid =
          std::format("00000000-0000-4000-8000-{:012x}", i + 0x3000);
      constraint.from = kTestWaypointUuid;
      constraint.data = values[i];
      constraint.enabled = i != values.size() - 1;
      trajectory.params.constraints.push_back(std::move(constraint));
    }
    const auto id = trajectory.uuid;
    document.trajectories =
        document.trajectories.set(id, std::move(trajectory));
    return std::make_shared<const Document>(std::move(document));
  };
  const auto first = makeDocument(1);
  const auto second = makeDocument(2);
  SnapshotHistory history{first};
  history.Record(first, second);
  const auto restored = history.Undo(second);
  Require(restored &&
              wpi::util::json{restored->trajectories.at(kTestTrajectoryUuid)} ==
                  wpi::util::json{first->trajectories.at(kTestTrajectoryUuid)},
          "history did not restore all constraint evaluation values");
  const auto redone = history.Redo(restored);
  Require(redone &&
              wpi::util::json{redone->trajectories.at(kTestTrajectoryUuid)} ==
                  wpi::util::json{second->trajectories.at(kTestTrajectoryUuid)},
          "history did not redo all constraint evaluation values");

  auto persisted = *first;
  persisted.variablesSource += "\nbroken: Length = missing;\n";
  DocumentStore store{persisted};
  const auto initial = SerializeDocument(*store.Snapshot());
  Require(initial.trajectories == SerializeDocument(persisted).trajectories,
          "projection did not retain all persisted constraint values");
  DocumentContent reordered = *store.Snapshot();
  auto trajectory = reordered.trajectories.at(kTestTrajectoryUuid);
  std::reverse(trajectory.params.constraints.begin(),
               trajectory.params.constraints.end());
  reordered.trajectories =
      reordered.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(std::move(reordered));
  const auto restoredValues =
      evaluation::MaterializeTrajectory(*store.Snapshot(), kTestTrajectoryUuid);
  const auto& originalValues =
      persisted.trajectories.at(kTestTrajectoryUuid).params.constraints;
  for (std::size_t i = 0; i < originalValues.size(); ++i) {
    Require(wpi::util::json{restoredValues.params.constraints[i]} ==
                wpi::util::json{originalValues[originalValues.size() - i - 1]},
            "reordered constraint lost its projected value");
  }
  const auto changed = SerializeDocument(*store.Snapshot());
  Require(store.Undo() &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  initial.trajectories &&
              store.Redo() &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  changed.trajectories,
          "constraint projections were not restored by history");
}

void TestEvaluationProjection() {
  auto input = MakeTestDocument();
  input.variablesSource += "\ndelay: Time = 1 s;\nspeed: LinVel = 2 m/s;\n";
  auto trajectory = input.trajectories.at(kTestTrajectoryUuid);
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
  input.trajectories = input.trajectories.set(trajectory.uuid, trajectory);

  DocumentStore store{input};
  const auto original = store.Snapshot();
  const auto& authored = original->trajectories.at(kTestTrajectoryUuid);
  Require(!original->project.config && original->evaluation.config &&
              !authored.params.targetDt.value &&
              !authored.params.waypoints.front().pose.value &&
              !std::get<constraints::MaxLinearVelocity>(
                   authored.params.constraints.front().data)
                   .max.value &&
              !authored.events.front().from.offset.value,
          "published authored content contains evaluation caches");
  DocumentContent forged = *original;
  forged.project.config = original->evaluation.config;
  forged.project.config->mass = wpi::units::kilogram_t{99};
  auto forgedTrajectory = forged.trajectories.at(kTestTrajectoryUuid);
  forgedTrajectory.params.waypoints.front().pose.value = wpi::math::Pose2d{
      wpi::units::meter_t{99}, wpi::units::meter_t{0}, wpi::math::Rotation2d{}};
  forged.trajectories =
      forged.trajectories.set(forgedTrajectory.uuid, forgedTrajectory);
  store.Commit(std::move(forged));
  Require(store.Snapshot() == original && store.Revision() == 0,
          "caller-supplied evaluation caches changed the session");
  DocumentPersistence persistence;
  persistence.MarkSaved(SerializeDocument(*original), {});
  Require(!persistence.IsTrajectoryFileDirty(original, kTestTrajectoryUuid),
          "initial projection did not match its saved file");

  auto source = original->variablesSource;
  source.replace(source.find("2 m;"), 4, "4 m;");
  source.replace(source.find("1 s;"), 4, "3 s;");
  source.replace(source.find("2 m/s;"), 6, "5 m/s;");
  store.UpdateVariables(source);
  const auto updated = store.Snapshot();
  const auto beforeDraft = SerializeDocument(*updated);
  const auto evaluated =
      evaluation::MaterializeTrajectory(*updated, kTestTrajectoryUuid);
  Require(updated->trajectories.find(kTestTrajectoryUuid) == &authored &&
              persistence.IsTrajectoryFileDirty(updated, kTestTrajectoryUuid) &&
              evaluated.params.waypoints.front().pose.value->X().value() == 4 &&
              std::get<constraints::MaxLinearVelocity>(
                  evaluated.params.constraints.front().data)
                      .max.value->value() == 5 &&
              evaluated.events.front().from.offset.value->value() == 3 &&
              evaluation::MaterializeTrajectory(*original, kTestTrajectoryUuid)
                      .params.waypoints.front()
                      .pose.value->X()
                      .value() == 2,
          "projection changes did not retain sharing or update file dirtiness");

  DocumentContent draft = *updated;
  trajectory = draft.trajectories.at(kTestTrajectoryUuid);
  std::swap(trajectory.params.waypoints[0], trajectory.params.waypoints[1]);
  trajectory.params.waypoints[0].pose.source = "missing";
  trajectory.params.waypoints[1].pose.source = "missing";
  trajectory.params.waypoints[0].pose.value = wpi::math::Pose2d{
      wpi::units::meter_t{99}, wpi::units::meter_t{0}, wpi::math::Rotation2d{}};
  auto added = trajectory.params.waypoints[0];
  added.uuid = "00000000-0000-4000-8000-000000003100";
  added.pose.value.reset();
  trajectory.params.waypoints.push_back(added);
  std::get<constraints::MaxLinearVelocity>(
      trajectory.params.constraints.front().data)
      .max.source = "missing";
  trajectory.events.front().from.offset.source = "missing";
  draft.trajectories = draft.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(std::move(draft));
  const auto invalid = store.Snapshot();
  const auto invalidFiles = SerializeDocument(*invalid);
  const auto retained =
      evaluation::MaterializeTrajectory(*invalid, kTestTrajectoryUuid);
  Require(!queries::CanGenerate(*invalid, kTestTrajectoryUuid) &&
              retained.params.waypoints[0].pose.value->X().value() == 3 &&
              retained.params.waypoints[1].pose.value->X().value() == 4 &&
              !retained.params.waypoints[2].pose.value &&
              std::get<constraints::MaxLinearVelocity>(
                  retained.params.constraints.front().data)
                      .max.value->value() == 5 &&
              retained.events.front().from.offset.value->value() == 3 &&
              !invalid->trajectories.at(kTestTrajectoryUuid)
                   .params.waypoints.front()
                   .pose.value,
          "invalid or reordered drafts did not retain identity-based caches");
  DocumentStore reloaded{DeserializeDocument(invalidFiles)};
  Require(SerializeDocument(*reloaded.Snapshot()).trajectories ==
              invalidFiles.trajectories,
          "reloading an invalid draft lost persisted evaluation caches");
  Require(store.Undo() &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  beforeDraft.trajectories &&
              store.Redo() &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  invalidFiles.trajectories,
          "history did not restore the evaluation projection exactly");

  auto movedInput = MakeTestDocument();
  auto second = movedInput.trajectories.at(kTestTrajectoryUuid);
  second.uuid = "00000000-0000-4000-8000-000000003200";
  second.params.waypoints[0].uuid = "00000000-0000-4000-8000-000000003201";
  second.params.waypoints[1].uuid = "00000000-0000-4000-8000-000000003202";
  movedInput.trajectories = movedInput.trajectories.set(second.uuid, second);
  DocumentStore movedStore{movedInput};
  DocumentContent movedDraft = *movedStore.Snapshot();
  auto first = movedDraft.trajectories.at(kTestTrajectoryUuid);
  second = movedDraft.trajectories.at(second.uuid);
  auto moved = first.params.waypoints.front();
  first.params.waypoints.erase(first.params.waypoints.begin());
  moved.pose.source = "missing";
  second.params.waypoints.push_back(moved);
  movedDraft.trajectories =
      movedDraft.trajectories.set(first.uuid, first).set(second.uuid, second);
  movedStore.Commit(std::move(movedDraft));
  const auto transferred =
      evaluation::MaterializeTrajectory(*movedStore.Snapshot(), second.uuid);
  Require(transferred.params.waypoints.back().pose.value->X().value() == 2,
          "moving an invalid waypoint lost its last-valid value");

  auto exactInput = MakeTestDocument();
  exactInput.variablesSource += "\nbroken: Length = missing;\n";
  auto exactTrajectory = exactInput.trajectories.at(kTestTrajectoryUuid);
  exactTrajectory.params.waypoints.front().pose.value =
      wpi::math::Pose2d{wpi::units::meter_t{-0.0}, wpi::units::meter_t{0},
                        wpi::math::Rotation2d{}};
  exactInput.trajectories =
      exactInput.trajectories.set(exactTrajectory.uuid, exactTrajectory);
  DocumentStore exactStore{exactInput};
  exactStore.UpdateVariables(exactInput.variablesSource + "\n");
  const auto negativeZero = [&] {
    return std::bit_cast<std::uint64_t>(
        evaluation::MaterializeTrajectory(*exactStore.Snapshot(),
                                          kTestTrajectoryUuid)
            .params.waypoints.front()
            .pose.value->X()
            .value());
  };
  Require(negativeZero() == std::bit_cast<std::uint64_t>(-0.0) &&
              exactStore.Undo() &&
              negativeZero() == std::bit_cast<std::uint64_t>(-0.0) &&
              exactStore.Redo() &&
              negativeZero() == std::bit_cast<std::uint64_t>(-0.0),
          "projection history did not retain exact cached geometry");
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
  Require(queries::CanGenerate(*original, kTestTrajectoryUuid),
          "history evaluation fixture is invalid");
  const auto originalSerialized = SerializeDocument(*store.Snapshot());
  auto changed = document.variablesSource;
  changed.replace(changed.find("2 m;"), 4, "4 m;");
  changed.replace(changed.find("1 s;"), 4, "3 s;");
  changed.replace(changed.find("2 m/s;"), 6, "5 m/s;");
  store.UpdateVariables(changed);
  const auto updated = store.Snapshot();
  const auto updatedSerialized = SerializeDocument(*store.Snapshot());
  Require(updatedSerialized.trajectories != originalSerialized.trajectories,
          "variable edits did not reevaluate trajectory values");
  const auto undoPeek = store.UndoSnapshot();
  Require(undoPeek && store.Undo() && store.Snapshot() == undoPeek &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  originalSerialized.trajectories &&
              store.Snapshot()->evaluation.context.evaluate("length").value() ==
                  2 &&
              store.Redo() &&
              SerializeDocument(*store.Snapshot()).trajectories ==
                  updatedSerialized.trajectories &&
              updated->evaluation.context.evaluate("length").value() == 4,
          "evaluation history lost cached values or published context");

  store.UpdateVariables(changed + "\nbroken: Length = missing;\n");
  const auto invalid = store.Snapshot();
  const auto invalidSerialized = SerializeDocument(*store.Snapshot());
  Require(
      !invalid->evaluation.variablesValid && store.Undo() &&
          store.Snapshot()->evaluation.variablesValid && store.Redo() &&
          !store.Snapshot()->evaluation.variablesValid &&
          SerializeDocument(*store.Snapshot()).trajectories ==
              invalidSerialized.trajectories &&
          store.Snapshot()->evaluation.diagnostics.size() ==
              invalid->evaluation.diagnostics.size() &&
          store.Snapshot()->evaluation.context.evaluate("length").value() == 4,
      "history lost an invalid draft or stale evaluated values");
}

void TestPublicationAndDraftHistory() {
  DocumentStore store{MakeTestDocument()};
  const auto original = store.Snapshot();
  for (const auto& diagnostic : original->evaluation.diagnostics) {
    std::cerr << diagnostic.field << ": " << diagnostic.message << '\n';
  }
  Require(original->evaluation.variablesValid &&
              original->evaluation.configValid &&
              queries::CanGenerate(*original, kTestTrajectoryUuid),
          "valid source did not materialize config and trajectory");
  Require(original->evaluation.config->mass.value() == 5,
          "config was not evaluated in SI units");
  const auto& config = *original->evaluation.config;
  Require(config.inertia.value() == 3 && config.radius.value() == 0.05 &&
              config.motor.stallTorque.value() == 1 &&
              std::abs(config.motor.freeSpeed.value() - 2 * std::numbers::pi) <
                  1e-9 &&
              config.wheels.differential->trackwidth.value() == 0.5,
          "typed config fields did not retain evaluated SI values");
  const auto metrics = evaluation::EvaluateRobotMetrics(
      evaluation::MaterializeProject(*original));
  Require(std::abs(metrics.motorAcceleration - 96) < 1e-9 &&
              std::abs(metrics.floorSpeed - std::numbers::pi / 60) < 1e-9 &&
              std::abs(metrics.floorAcceleration - 9.81) < 1e-9 &&
              std::abs(metrics.angularAcceleration - 4.0875) < 1e-9,
          "robot metrics did not use evaluated SI values");
  Require(evaluation::MaterializeTrajectory(*original, kTestTrajectoryUuid)
                  .params.waypoints.front()
                  .pose.value->X()
                  .value() == 2,
          "waypoint did not use the variables document");
  store.UpdateVariables(std::string{kConfigSource} +
                        "broken: Length = missing;\n");
  Require(!store.Snapshot()->evaluation.variablesValid &&
              !queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid) &&
              !store.Snapshot()->evaluation.diagnostics.empty(),
          "invalid draft was not diagnosed and generation-blocked");
  Require(
      store.Snapshot()->evaluation.context.evaluate("length").value() == 2 &&
          original->evaluation.variablesValid &&
          SerializeDocument(*store.Snapshot())
              .variables.ends_with("broken: Length = missing;\n"),
      "invalid draft replaced the published context or was not savable");
  Require(
      store.Undo() && store.Snapshot()->evaluation.variablesValid &&
          store.Redo() && !store.Snapshot()->evaluation.variablesValid,
      "variables text and publication state did not participate in history");
  auto changed = std::string{kConfigSource};
  changed.replace(changed.find("2 m"), 3, "3 m");
  changed.replace(changed.find("5 kg"), 4, "-5 kg");
  store.UpdateVariables(changed);
  Require(
      store.Snapshot()->evaluation.variablesValid &&
          !store.Snapshot()->evaluation.configValid &&
          store.Snapshot()->evaluation.context.evaluate("length").value() ==
              3 &&
          store.Snapshot()->evaluation.config->mass.value() == 5,
      "invalid config blocked valid variable publication or lost its cache");
  Reject(
      [&] { codegen::java::RenderVariables(*store.Snapshot(), "frc.robot"); });
  DocumentStore restarted{MakeTestDocument()};
  restarted.Reload(DeserializeDocument(SerializeDocument(*store.Snapshot())));
  Require(!restarted.Snapshot()->evaluation.configValid,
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
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "disabled invalid constraint blocked generation");
  trajectory.params.constraints.front().enabled = true;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(document);
  Require(!queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid) &&
              !store.Snapshot()->evaluation.diagnostics.empty(),
          "enabled unresolved constraint was not diagnosed");
  auto& active = trajectory.params.constraints.front();
  active.from = kTestWaypointUuid;
  active.data = constraints::MaxLinearVelocity{{"2 m/s", std::nullopt}};
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  store.Commit(document);
  const auto evaluatedTrajectory =
      evaluation::MaterializeTrajectory(*store.Snapshot(), kTestTrajectoryUuid);
  const auto& evaluated = evaluatedTrajectory.params.constraints.front();
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid) &&
              std::get<constraints::MaxLinearVelocity>(evaluated.data)
                      .max.value->value() == 2,
          "active constraint was not evaluated");
  active.data = constraints::StopPoint{};
  active.to = kTestEndWaypointUuid;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  Reject([&] { store.Commit(document); });
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "rejected stop point range changed the current snapshot");
  trajectory.params.constraints.clear();
  trajectory.params.waypoints.back().uuid = kTestWaypointUuid;
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  Reject([&] { store.Commit(document); });
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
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
    candidate.evaluation.context = store.Snapshot()->evaluation.context;
    const auto expected = evaluation::EvaluateDocument(candidate);
    const auto serialized = SerializeDocument(expected);
    store.Commit(std::move(candidate));
    const auto actual = store.Snapshot();
    const auto actualSerialized = SerializeDocument(*store.Snapshot());
    Require(
        actualSerialized.project == serialized.project &&
            actualSerialized.trajectories == serialized.trajectories &&
            actualSerialized.variables == serialized.variables &&
            actual->evaluation.variablesValid ==
                expected.evaluation.variablesValid &&
            actual->evaluation.configValid == expected.evaluation.configValid &&
            actual->evaluation.diagnostics.size() ==
                expected.evaluation.diagnostics.size(),
        "incremental evaluation differs from full evaluation");
    for (std::size_t i = 0; i < expected.evaluation.diagnostics.size(); ++i) {
      Require(actual->evaluation.diagnostics[i].objectId ==
                      expected.evaluation.diagnostics[i].objectId &&
                  actual->evaluation.diagnostics[i].field ==
                      expected.evaluation.diagnostics[i].field &&
                  actual->evaluation.diagnostics[i].message ==
                      expected.evaluation.diagnostics[i].message,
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
  Require(!queries::CanGenerate(*store.Snapshot(), secondId),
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
  Require(!queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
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
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "fixed constraint retained stale diagnostics");

  candidate = *store.Snapshot();
  auto invalidTrajectory = candidate.trajectories.at(secondId);
  invalidTrajectory.name = "Invalid expression renamed";
  candidate.trajectories =
      candidate.trajectories.set(secondId, invalidTrajectory);
  compareFull(candidate);
  Require(!queries::CanGenerate(*store.Snapshot(), secondId),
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
  Require(
      evaluation::MaterializeTrajectory(*store.Snapshot(), kTestTrajectoryUuid)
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
    candidate.evaluation.context = before->evaluation.context;
    const auto expected = evaluation::EvaluateDocument(candidate);
    const auto expectedSerialized = SerializeDocument(expected);
    store.Commit(std::move(candidate));
    const auto actual = store.Snapshot();
    const auto actualSerialized = SerializeDocument(*store.Snapshot());
    Require(
        actualSerialized.project == expectedSerialized.project &&
            actualSerialized.trajectories == expectedSerialized.trajectories &&
            actualSerialized.variables == expectedSerialized.variables &&
            actual->evaluation.diagnostics.size() ==
                expected.evaluation.diagnostics.size(),
        "dependency invalidation differs from full evaluation");
    for (std::size_t i = 0; i < expected.evaluation.diagnostics.size(); ++i) {
      Require(actual->evaluation.diagnostics[i].objectId ==
                      expected.evaluation.diagnostics[i].objectId &&
                  actual->evaluation.diagnostics[i].field ==
                      expected.evaluation.diagnostics[i].field &&
                  actual->evaluation.diagnostics[i].message ==
                      expected.evaluation.diagnostics[i].message,
              "dependency invalidation produced incorrect diagnostics");
    }
    const auto actualX =
        evaluation::MaterializeTrajectory(*actual, kTestTrajectoryUuid)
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
  Require(!queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "invalid dependent interval did not block generation");
  candidate = *store.Snapshot();
  candidate.variablesSource.replace(candidate.variablesSource.find("-1 s"), 4,
                                    "0.02 s");
  compareFull(candidate, 4);
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "corrected dependent interval remained invalid");

  auto globalDocument = MakeTestDocument();
  globalDocument.evaluation.context.set_variable("customPose",
                                                 wpi::math::Pose2d{});
  auto globalTrajectory = globalDocument.trajectories.at(kTestTrajectoryUuid);
  globalTrajectory.params.waypoints[0].pose.source = "customPose";
  globalDocument.trajectories =
      globalDocument.trajectories.set(kTestTrajectoryUuid, globalTrajectory);
  DocumentStore globalStore{globalDocument};
  Require(queries::CanGenerate(*globalStore.Snapshot(), kTestTrajectoryUuid),
          "direct context variable was not evaluated");
  auto renamed = *globalStore.Snapshot();
  renamed.variablesSource +=
      "\nnamespace customPose { distance: Length = 1 m; }\n";
  renamed.evaluation.context = globalStore.Snapshot()->evaluation.context;
  const auto full = evaluation::EvaluateDocument(renamed);
  globalStore.Commit(std::move(renamed));
  Require(!queries::CanGenerate(*globalStore.Snapshot(), kTestTrajectoryUuid) &&
              globalStore.Snapshot()->evaluation.diagnostics.size() ==
                  full.evaluation.diagnostics.size() &&
              !full.evaluation.diagnostics.empty() &&
              globalStore.Snapshot()->evaluation.diagnostics.front().message ==
                  full.evaluation.diagnostics.front().message,
          "namespace changes did not invalidate name resolution");
  auto removed = *globalStore.Snapshot();
  removed.variablesSource = kConfigSource;
  const auto expected = evaluation::EvaluateDocument(removed);
  globalStore.Commit(std::move(removed));
  Require(!queries::CanGenerate(*globalStore.Snapshot(), kTestTrajectoryUuid) &&
              globalStore.Snapshot()->evaluation.diagnostics.size() ==
                  expected.evaluation.diagnostics.size() &&
              !expected.evaluation.diagnostics.empty() &&
              globalStore.Snapshot()->evaluation.diagnostics.front().message ==
                  expected.evaluation.diagnostics.front().message,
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
  Require(configStore.Snapshot()->evaluation.configValid &&
              configStore.Snapshot()->evaluation.config->mass.value() == 7,
          "config did not update after a transitive variable edit");
  source.replace(source.find("externalMass: Mass = 7 kg;"),
                 std::string{"externalMass: Mass = 7 kg;"}.size(),
                 "externalMass: Mass = -1 kg;");
  configStore.UpdateVariables(source);
  Require(!configStore.Snapshot()->evaluation.configValid &&
              configStore.Snapshot()->evaluation.config->mass.value() == 7,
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
  Require(historyStore.Snapshot()->evaluation.variablesValid &&
              !historyStore.CanRedo() &&
              historyStore.Snapshot()
                      ->evaluation.context.evaluate("length")
                      .value() == 5,
          "editing an undone snapshot reused the wrong variable context");
}

void TestDirtyTracking() {
  DocumentStore store{MakeTestDocument()};
  DocumentPersistence persistence;
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "unsaved document was not dirty");
  auto saved = SerializeDocument(*store.Snapshot());
  auto formatted = saved;
  formatted.project = "\n " + formatted.project + "\n";
  formatted.trajectories.at(kTestTrajectoryUuid) =
      "\t" + formatted.trajectories.at(kTestTrajectoryUuid) + "\n";
  persistence.MarkSaved(formatted, {});
  Require(!persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "equivalent saved JSON was marked dirty");
  auto extra = formatted;
  auto projectJson = wpi::util::json::parse_or_throw(extra.project);
  projectJson["extra"] = true;
  extra.project = projectJson.to_string();
  persistence.MarkSaved(extra, {});
  Require(persistence.IsProjectDirty(store.Snapshot()),
          "unknown saved properties were ignored");
  persistence.MarkSaved(formatted, {});

  auto copy = store;
  auto copyPersistence = persistence;
  auto copyCandidate = *copy.Snapshot();
  copyCandidate.project.name = "Copy";
  copy.Commit(std::move(copyCandidate));
  Require(copyPersistence.IsProjectDirty(copy.Snapshot()) &&
              !persistence.IsProjectDirty(store.Snapshot()),
          "copied stores did not retain independent dirty results");

  auto candidate = *store.Snapshot();
  candidate.project.name = "Updated";
  auto trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Updated";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(candidate));
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "changed document retained clean dirty-check results");
  Require(store.Undo() && !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "undo did not restore clean dirty-check results");
  Require(store.Redo() && persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "redo did not restore dirty results");
  persistence.MarkSaved(saved, {});
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "saving an older snapshot marked newer edits clean");
  saved = SerializeDocument(*store.Snapshot());
  persistence.MarkSaved(saved, {});
  Require(!persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "saving the current snapshot did not clear dirty results");

  SaveResult failed;
  failed.projectError = "project write failed";
  failed.trajectoryErrors.emplace(kTestTrajectoryUuid,
                                  "trajectory write failed");
  persistence.MarkSaved(saved, failed);
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "failed saves retained clean results");
  persistence.MarkSaved(saved, {});
  Require(!persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "successful retry did not clear dirty results");

  persistence.MarkSaved(saved, {});
  std::atomic<bool> clean{true};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      for (int j = 0; j < 50; ++j) {
        if (persistence.IsProjectDirty(store.Snapshot()) ||
            persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                              kTestTrajectoryUuid)) {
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
  persistence.MarkSaved(invalid, {});
  Reject([&] { persistence.IsProjectDirty(store.Snapshot()); });
  Reject([&] { persistence.IsProjectDirty(store.Snapshot()); });
  invalid = saved;
  invalid.trajectories.at(kTestTrajectoryUuid) = "not json";
  persistence.MarkSaved(invalid, {});
  Reject([&] {
    persistence.IsTrajectoryFileDirty(store.Snapshot(), kTestTrajectoryUuid);
  });
  Reject([&] {
    persistence.IsTrajectoryFileDirty(store.Snapshot(), kTestTrajectoryUuid);
  });
  persistence.MarkSaved(saved, {});

  constexpr auto missingId = "00000000-0000-4000-8000-000000009001";
  Require(!persistence.IsTrajectoryFileDirty(store.Snapshot(), missingId),
          "unknown trajectory was marked dirty");
  auto additional = saved;
  additional.trajectories.emplace(
      missingId, additional.trajectories.at(kTestTrajectoryUuid));
  persistence.MarkSaved(additional, {});
  Require(persistence.IsTrajectoryFileDirty(store.Snapshot(), missingId),
          "saved trajectory absent from the snapshot was not dirty");
  failed = {};
  failed.trajectoryErrors.emplace(missingId, "write failed");
  persistence.MarkSaved(additional, failed);
  Require(!persistence.IsTrajectoryFileDirty(store.Snapshot(), missingId),
          "failed trajectory save retained an outdated dirty result");

  candidate = *store.Snapshot();
  candidate.project.name = "Changed before reload";
  trajectory = candidate.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "Changed before reload";
  candidate.trajectories =
      candidate.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(std::move(candidate));
  Require(persistence.IsProjectDirty(store.Snapshot()) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "reload fixture was not dirty");
  auto malformed = saved;
  malformed.project = "not json";
  const auto beforeReload = store.Snapshot();
  const auto beforeReloadRevision = store.Revision();
  Reject([&] { workspace::Reload(store, persistence, malformed); });
  malformed = saved;
  auto duplicateId = wpi::util::json::parse_or_throw(malformed.project);
  duplicateId["uuid"] = kTestTrajectoryUuid;
  malformed.project = duplicateId.to_string();
  Reject([&] { workspace::Reload(store, persistence, malformed); });
  Require(store.Snapshot() == beforeReload &&
              store.Revision() == beforeReloadRevision &&
              persistence.IsProjectDirty(store.Snapshot()),
          "failed reload changed the session or saved baseline");
  bool reloadNotified = false;
  bool reloadWasClean = false;
  const auto listener = store.Subscribe(
      [&](const std::shared_ptr<const Document>& snapshot, std::uint64_t) {
        reloadNotified = true;
        reloadWasClean =
            !persistence.IsProjectDirty(snapshot) &&
            !persistence.IsTrajectoryFileDirty(snapshot, kTestTrajectoryUuid);
      });
  workspace::Reload(store, persistence, saved);
  store.Unsubscribe(listener);
  Require(reloadNotified && reloadWasClean &&
              store.TakeNotificationErrors().empty() &&
              !persistence.IsProjectDirty(store.Snapshot()) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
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
  static_cast<DocumentContent&>(document) =
      evaluation::MaterializeContent(document);
  document.evaluation.trajectoryValues = {};
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  auto check = [&](bool dirty, const char* message) {
    document.trajectories =
        document.trajectories.set(kTestTrajectoryUuid, trajectory);
    Require(queries::AreTrajectoryParametersDirty(document,
                                                  kTestTrajectoryUuid) == dirty,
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
  DocumentPersistence persistence;
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "generation and saved-file dirty states were not independent");
  persistence.MarkSaved(SerializeDocument(*store.Snapshot()), {});
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                 kTestTrajectoryUuid),
          "saving changed generation parameter state");
  auto edited = *store.Snapshot();
  auto equivalent = edited.trajectories.at(kTestTrajectoryUuid);
  equivalent.params.waypoints.front().pose.source = "Pose(200 cm, 0 m, 0 rad)";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, equivalent);
  store.Commit(std::move(edited));
  Require(queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid) &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              persistence.IsTrajectoryFileDirty(store.Snapshot(),
                                                kTestTrajectoryUuid),
          "equivalent expression changed generation parameter state");
  edited = *store.Snapshot();
  equivalent = edited.trajectories.at(kTestTrajectoryUuid);
  equivalent.params.waypoints.front().pose.source = "invalid";
  edited.trajectories =
      edited.trajectories.set(kTestTrajectoryUuid, equivalent);
  store.Commit(std::move(edited));
  Require(!queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid) &&
              !store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "parameter comparison unexpectedly validated an expression draft");
  auto saved = SerializeDocument(*store.Snapshot());
  saved.trajectories.at(kTestTrajectoryUuid) = "not json";
  persistence.MarkSaved(saved, {});
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid),
          "generation parameter check parsed saved JSON");
  Reject([&] {
    persistence.IsTrajectoryFileDirty(store.Snapshot(), kTestTrajectoryUuid);
  });
  Reject([&] { store.IsTrajectoryDirty("missing"); });
}

void TestGeneratedTrajectoryRebase() {
  const auto makeGenerated = [](const DocumentStore& store,
                                const std::string& id = kTestTrajectoryUuid) {
    auto generated = evaluation::MaterializeTrajectory(*store.Snapshot(), id);
    generated.snapshot = generated.params;
    generated.config = store.Snapshot()->evaluation.config;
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
    return generated;
  };

  auto document = MakeTestDocument();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  EventMarker marker;
  marker.uuid = kTestStartEventUuid;
  marker.name = "start";
  marker.from.target = kTestWaypointUuid;
  marker.from.offset.source = "0 s";
  trajectory.events.push_back(marker);
  document.trajectories =
      document.trajectories.set(trajectory.uuid, trajectory);
  auto other = trajectory;
  other.uuid = "00000000-0000-4000-8000-000000002010";
  other.params.waypoints[0].uuid = "00000000-0000-4000-8000-000000002011";
  other.params.waypoints[1].uuid = "00000000-0000-4000-8000-000000002012";
  other.events.clear();
  document.trajectories = document.trajectories.set(other.uuid, other);

  DocumentStore parallel{document};
  auto first = makeGenerated(parallel);
  auto second = makeGenerated(parallel, other.uuid);
  parallel.CommitGeneratedTrajectory(std::move(first));
  parallel.CommitGeneratedTrajectory(std::move(second));
  Require(parallel.Snapshot()->trajectories.at(kTestTrajectoryUuid).output &&
              parallel.Snapshot()->trajectories.at(other.uuid).output,
          "concurrent generation results could not both be accepted");

  DocumentStore store{document, 1};
  auto generated = makeGenerated(store);
  generated.name = "generator must not overwrite edits";
  auto edited = *store.Snapshot();
  trajectory = edited.trajectories.at(kTestTrajectoryUuid);
  trajectory.name = "renamed";
  trajectory.params.waypoints.front().pose.source = "Pose(200 cm, 0 m, 0 rad)";
  trajectory.events[0].name = "renamed event";
  trajectory.events[0].from.target = WaypointBoundary::Last;
  trajectory.events[0].from.offset.source = "invalid";
  auto added = marker;
  added.uuid = "00000000-0000-4000-8000-000000002013";
  added.name = "added";
  added.from.target = WaypointBoundary::First;
  trajectory.events.push_back(added);
  auto unresolved = added;
  unresolved.uuid = "00000000-0000-4000-8000-000000002014";
  unresolved.name = "disabled";
  unresolved.enabled = false;
  unresolved.from.target = "00000000-0000-4000-8000-000000002015";
  unresolved.from.targetTime = wpi::units::second_t{9};
  trajectory.events.push_back(unresolved);
  other = edited.trajectories.at(other.uuid);
  other.params.waypoints.front().pose.source = "Pose(5 m, 0 m, 0 rad)";
  edited.trajectories = edited.trajectories.set(trajectory.uuid, trajectory);
  edited.trajectories = edited.trajectories.set(other.uuid, other);
  store.Commit(std::move(edited));
  store.UpdateVariables(store.Snapshot()->variablesSource +
                        "\nunused: Length = 9 m;\n");
  Require(!queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "invalid event draft did not block a new generation");
  store.CommitGeneratedTrajectory(std::move(generated));
  const auto& accepted = store.Snapshot()->trajectories.at(kTestTrajectoryUuid);
  Require(accepted.name == "renamed" &&
              accepted.params.waypoints.front().pose.source ==
                  "Pose(200 cm, 0 m, 0 rad)" &&
              accepted.output && accepted.snapshot &&
              accepted.events.size() == 3 &&
              accepted.events[0].name == "renamed event" &&
              accepted.events[0].from.offset.source == "invalid" &&
              accepted.events[0].from.targetTime == wpi::units::second_t{1} &&
              accepted.events[1].from.targetTime == wpi::units::second_t{0} &&
              !accepted.events[2].from.targetTime &&
              store.Snapshot()
                      ->trajectories.at(other.uuid)
                      .params.waypoints.front()
                      .pose.source == "Pose(5 m, 0 m, 0 rad)",
          "generation did not preserve unrelated edits and update event times");
  const auto restored =
      DeserializeDocument(SerializeDocument(*store.Snapshot()));
  const auto& restoredTrajectory =
      restored.trajectories.at(kTestTrajectoryUuid);
  Require(restoredTrajectory.output && restoredTrajectory.name == "renamed" &&
              restoredTrajectory.events[0].from.targetTime ==
                  wpi::units::second_t{1} &&
              restored.trajectories.at(other.uuid)
                      .params.waypoints.front()
                      .pose.source == "Pose(5 m, 0 m, 0 rad)",
          "rebased generation did not serialize with the current edits");
  Require(store.Undo() &&
              !store.Snapshot()->trajectories.at(kTestTrajectoryUuid).output &&
              store.Redo() &&
              store.Snapshot()->trajectories.at(kTestTrajectoryUuid).output,
          "rebased generation was not recorded in history");

  DocumentStore changedParameters{MakeTestDocument()};
  auto staleParameters = makeGenerated(changedParameters);
  auto parameterEdit = *changedParameters.Snapshot();
  trajectory = parameterEdit.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints.front().pose.source = "Pose(4 m, 0 m, 0 rad)";
  parameterEdit.trajectories =
      parameterEdit.trajectories.set(trajectory.uuid, trajectory);
  changedParameters.Commit(std::move(parameterEdit));
  const auto parameterRevision = changedParameters.Revision();
  Reject([&] { changedParameters.CommitGeneratedTrajectory(staleParameters); });
  Require(changedParameters.Revision() == parameterRevision &&
              !changedParameters.Snapshot()
                   ->trajectories.at(kTestTrajectoryUuid)
                   .output,
          "rejected stale parameters changed the session");
  Require(changedParameters.Undo(), "parameter edit could not be undone");
  changedParameters.CommitGeneratedTrajectory(std::move(staleParameters));
  Require(changedParameters.Snapshot()
              ->trajectories.at(kTestTrajectoryUuid)
              .output.has_value(),
          "generation did not accept reverted parameters");

  DocumentStore changedConfig{MakeTestDocument()};
  auto staleConfig = makeGenerated(changedConfig);
  auto source = changedConfig.Snapshot()->variablesSource;
  source.replace(source.find("5 kg"), 4, "7 kg");
  changedConfig.UpdateVariables(source);
  Reject([&] { changedConfig.CommitGeneratedTrajectory(staleConfig); });

  DocumentStore invalidInputs{MakeTestDocument()};
  auto cachedInputs = makeGenerated(invalidInputs);
  auto invalidEdit = *invalidInputs.Snapshot();
  trajectory = invalidEdit.trajectories.at(kTestTrajectoryUuid);
  trajectory.params.waypoints.front().pose.source = "invalid";
  invalidEdit.trajectories =
      invalidEdit.trajectories.set(trajectory.uuid, trajectory);
  invalidInputs.Commit(std::move(invalidEdit));
  Reject([&] { invalidInputs.CommitGeneratedTrajectory(cachedInputs); });

  DocumentStore invalidResult{MakeTestDocument()};
  auto inconsistent = makeGenerated(invalidResult);
  inconsistent.params.waypoints.front().pose.source = "Pose(5 m, 0 m, 0 rad)";
  Reject([&] { invalidResult.CommitGeneratedTrajectory(inconsistent); });
  auto badTimes = makeGenerated(invalidResult);
  badTimes.output->waypoints.push_back(wpi::units::second_t{2});
  badTimes.output->intervals.push_back(1);
  Reject([&] { invalidResult.CommitGeneratedTrajectory(badTimes); });
}

void TestTrajectoryConfigDirtyTracking() {
  DocumentStore store{MakeTestDocument()};
  Require(store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "missing generation config was treated as clean");

  auto document = *store.Snapshot();
  auto trajectory =
      evaluation::MaterializeTrajectory(document, kTestTrajectoryUuid);
  trajectory.snapshot = trajectory.params;
  trajectory.config = document.evaluation.config;
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, trajectory);
  store.Commit(document);
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              !store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              !store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "matching generation inputs were dirty");

  auto generated =
      evaluation::MaterializeTrajectory(*store.Snapshot(), kTestTrajectoryUuid);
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
    store.CommitGeneratedTrajectory(mismatched);
  } catch (const std::invalid_argument& error) {
    rejectedConfig = std::string{error.what()} ==
                     "generated trajectory does not match inputs";
  }
  Require(rejectedConfig, "generated trajectory accepted a mismatched config");
  store.CommitGeneratedTrajectory(std::move(generated));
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
              !queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "invalid trajectory draft appeared ready for generation");
  Require(store.Undo(), "invalid trajectory edit could not be undone");

  auto source = store.Snapshot()->variablesSource;
  source.replace(source.find("5 kg"), 4, "7 kg");
  store.UpdateVariables(source);
  Require(!store.IsTrajectoryDirty(kTestTrajectoryUuid) &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid) &&
              queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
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
  Require(!store.Snapshot()->evaluation.configValid &&
              store.Snapshot()->evaluation.config->mass.value() == 5 &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid) &&
              !queries::CanGenerate(*store.Snapshot(), kTestTrajectoryUuid),
          "invalid config reused a stale clean result");
  source.replace(source.find("-5 kg"), 5, "missing");
  store.UpdateVariables(source);
  Require(!store.Snapshot()->evaluation.variablesValid &&
              store.IsTrajectoryConfigDirty(kTestTrajectoryUuid) &&
              store.AreTrajectoryGenerationInputsDirty(kTestTrajectoryUuid),
          "invalid variables reused a stale clean config");

  document = *store.Snapshot();
  document.evaluation.variablesValid = true;
  document.evaluation.configValid = true;
  document.project.config.reset();
  document.evaluation.config.reset();
  Require(queries::IsTrajectoryConfigDirty(document, kTestTrajectoryUuid),
          "missing current config was treated as clean");
  Reject([&] { store.IsTrajectoryConfigDirty("missing"); });
  Reject([&] { store.AreTrajectoryGenerationInputsDirty("missing"); });
}

void TestRobotConfigComparison() {
  DocumentStore store{MakeTestDocument()};
  auto document = *store.Snapshot();
  auto trajectory = document.trajectories.at(kTestTrajectoryUuid);
  const auto baseline = *document.evaluation.config;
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
    Require(queries::IsTrajectoryConfigDirty(document, kTestTrajectoryUuid) &&
                wpi::util::json{baseline} != wpi::util::json{changed},
            "changed robot config field was ignored");
  }
  document.project.config = baseline;
  Require(!queries::IsTrajectoryConfigDirty(document, kTestTrajectoryUuid),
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
  DocumentPersistence persistence;
  Require(persistence.SaveFiles(store.Snapshot(), files).Success() &&
              !persistence.IsVariablesDirty(store.Snapshot()),
          "standalone variables were not saved");
  store.UpdateVariables("broken: Length = ;");
  Require(persistence.SaveFiles(store.Snapshot(), files).Success() &&
              !persistence.IsVariablesDirty(store.Snapshot()),
          "invalid variables draft could not be saved");
  DocumentStore reloaded{MakeTestDocument()};
  DocumentPersistence reloadedPersistence;
  workspace::ReloadFiles(reloaded, reloadedPersistence, files);
  Require(!reloaded.Snapshot()->evaluation.variablesValid &&
              reloaded.Snapshot()->variablesSource == "broken: Length = ;",
          "reload lost the authoritative invalid draft");
  std::filesystem::remove(variables);
  const auto result = persistence.SaveFiles(store.Snapshot(), files);
  Require(result.variablesError && !result.Success() &&
              persistence.IsVariablesDirty(store.Snapshot()) &&
              !std::filesystem::exists(variables),
          "missing variables file was silently recreated");
  Reject([&] { workspace::ReloadFiles(reloaded, reloadedPersistence, files); });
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

  const auto lifecycleRoot = buildDirectory / "v4-workspace-lifecycle";
  std::filesystem::create_directories(lifecycleRoot);
  const auto lifecycleProject = lifecycleRoot / "new-project.chor";
  const auto lifecycleVariables = lifecycleRoot / "variables.chex";
  const auto lifecycleTrajectory = lifecycleRoot / "route.traj";
  const auto readFile = [](const std::filesystem::path& path) {
    std::ifstream input{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  };
  DocumentFiles lifecycleFiles{lifecycleProject,
                               {{kTestTrajectoryUuid, lifecycleTrajectory}},
                               lifecycleVariables};
  auto lifecycleDocument = MakeTestDocument();
  lifecycleDocument.project.variablesFile = "variables.chex";
  const auto lifecycleSerialized = SerializeDocument(lifecycleDocument);

  workspace::CreateProjectFiles(lifecycleFiles, lifecycleSerialized);
  Require(
      std::filesystem::exists(lifecycleProject) &&
          std::filesystem::exists(lifecycleVariables) &&
          std::filesystem::exists(lifecycleTrajectory),
      "new project did not create project, variables, and trajectory files");
  Require(readFile(lifecycleVariables) == lifecycleDocument.variablesSource &&
              readFile(lifecycleProject) == lifecycleSerialized.project &&
              readFile(lifecycleTrajectory) ==
                  lifecycleSerialized.trajectories.at(kTestTrajectoryUuid),
          "new project files contain incorrect serialized content");
  Reject([&] {
    workspace::CreateProjectFiles(lifecycleFiles, lifecycleSerialized);
  });

  DocumentStore lifecycleStore{lifecycleDocument};
  DocumentPersistence lifecyclePersistence;
  const auto prepared =
      workspace::PrepareProjectReload(lifecycleStore, lifecycleFiles);
  auto changed = *lifecycleStore.Snapshot();
  changed.project.name = "Changed before reload";
  lifecycleStore.Commit(changed);
  Reject([&] {
    workspace::ApplyProjectReload(lifecycleStore, lifecyclePersistence,
                                  prepared);
  });

  workspace::DeleteTrajectoryFile(lifecycleFiles, kTestTrajectoryUuid);
  Require(!std::filesystem::exists(lifecycleTrajectory),
          "trajectory deletion did not permanently delete the file");
  Reject([&] {
    workspace::DeleteTrajectoryFile(lifecycleFiles, kTestTrajectoryUuid);
  });
  workspace::CreateTrajectoryFile(
      lifecycleFiles, kTestTrajectoryUuid,
      lifecycleSerialized.trajectories.at(kTestTrajectoryUuid));
  Require(std::filesystem::exists(lifecycleTrajectory),
          "trajectory creation did not restore the deleted file");

  std::filesystem::remove(lifecycleTrajectory);
  std::filesystem::remove(lifecycleVariables);
  std::filesystem::remove(lifecycleProject);
  std::filesystem::remove_all(lifecycleRoot);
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
  std::reverse(reversed.evaluation.variables.begin(),
               reversed.evaluation.variables.end());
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
  DocumentPersistence persistence;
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
    Require(SerializeDocument(*store.Snapshot()).trajectories.size() == 101,
            "serialized benchmark lost trajectories");
  });
  persistence.MarkSaved(SerializeDocument(*store.Snapshot()), {});
  std::size_t dirtyCount = 0;
  const auto dirtyMs = measure([&](int) {
    dirtyCount += persistence.IsProjectDirty(store.Snapshot());
    for (const auto& [id, trajectory] : store.Snapshot()->trajectories) {
      dirtyCount += persistence.IsTrajectoryFileDirty(store.Snapshot(), id);
    }
  });
  Require(dirtyCount == 0, "freshly saved benchmark document is dirty");
  auto generated = *store.Snapshot();
  for (const auto& [id, trajectory] : store.Snapshot()->trajectories) {
    auto withSnapshot =
        evaluation::MaterializeTrajectory(*store.Snapshot(), id);
    withSnapshot.snapshot = withSnapshot.params;
    generated.trajectories =
        generated.trajectories.set(id, std::move(withSnapshot));
  }
  const auto parametersMs = measure([&](int) {
    for (const auto& [id, trajectory] : generated.trajectories) {
      dirtyCount += queries::AreTrajectoryParametersDirty(generated, id);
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
      TestGeneratedTrajectoryRebase();
      TestRobotConfigComparison();
      return 0;
    }
    Require(argc == 2, "expected build directory");
    TestCompactHistory();
    TestComponentBoundaries();
    TestSessionPublication();
    TestConstraintEvaluationHistory();
    TestEvaluationProjection();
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
