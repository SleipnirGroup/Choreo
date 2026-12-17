// Copyright (c) Choreo contributors

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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

void TestCodegen() {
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
  document.project.codegen->root.clear();
  codegen::WriteFiles({}, document, {});

  document.project.codegen->language = CodeGenLanguage::Python;
  Reject([&] { codegen::WriteFiles({}, document, {}); });
}

void TestStableCodegenOrdering() {
  auto document = MakeTestDocument();
  const std::pair<std::string, std::string> trajectories[] = {
      {"id-b", "Alpha"}, {"id-a", "Alpha"}, {"id-z", "Zulu"}};
  for (const auto& ordered : trajectories) {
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

}  // namespace

int main(int argc, char** argv) {
  try {
    Require(argc == 2, "expected build directory");
    TestPublicationAndDraftHistory();
    TestActiveInputsAndIdentity();
    TestFiles(std::filesystem::absolute(argv[1]));
    TestCodegen();
    TestStableCodegenOrdering();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
