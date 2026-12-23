// Copyright (c) Choreo contributors

#pragma once

#include <utility>

#include "choreo/document/store.hpp"

inline constexpr char kTestProjectUuid[] =
    "00000000-0000-4000-8000-000000002001";
inline constexpr char kTestTrajectoryUuid[] =
    "00000000-0000-4000-8000-000000002004";
inline constexpr char kTestWaypointUuid[] =
    "00000000-0000-4000-8000-000000002005";
inline constexpr char kTestEndWaypointUuid[] =
    "00000000-0000-4000-8000-000000002009";
inline constexpr char kTestConstraintUuid[] =
    "00000000-0000-4000-8000-000000002006";
inline constexpr char kTestStartEventUuid[] =
    "00000000-0000-4000-8000-00000000200a";

inline constexpr char kConfigSource[] = R"(
length: Length = 2 m;
namespace config {
  mass: Mass = 5 kg;
  inertia: MoI = 3 kg*m^2;
  gearing: Number = 6;
  radius: Length = 0.05 m;
  cof: Number = 1;
  bumpers: Polygon = [Translation(0 m, 0 m), Translation(1 m, 0 m),
                      Translation(0 m, 1 m)];
  namespace wheels {
    namespace differential { trackwidth: Length = 0.5 m; }
  }
  namespace motor {
    freeSpeed: AngVel = 60 RPM;
    stallTorque: Torque = 1 N*m;
    kT: KT = 0.02 N*m/A;
    k_V: KV = 0.02 V*s/rad;
    supplyLimit: Current = 40 A;
    statorLimit: Current = 60 A;
  }
}
)";

inline choreo::document::Document MakeTestDocument() {
  using namespace choreo::document;
  Document document;
  document.project.uuid = kTestProjectUuid;
  document.project.name = "Test";
  document.project.fieldId = "k2026RebuiltWelded";
  document.project.variablesFile = "variables.chex";
  document.variablesSource = kConfigSource;
  Trajectory trajectory;
  trajectory.uuid = kTestTrajectoryUuid;
  trajectory.name = "Route";
  trajectory.params.targetDt.source = "0.02 s";
  Waypoint start;
  start.uuid = kTestWaypointUuid;
  start.pose.source = "Pose(length, 0 m, 0 rad)";
  start.intervals = 1;
  auto end = start;
  end.uuid = kTestEndWaypointUuid;
  end.pose.source = "Pose(3 m, 0 m, 0 rad)";
  trajectory.params.waypoints = {start, end};
  document.trajectories =
      document.trajectories.set(kTestTrajectoryUuid, std::move(trajectory));
  return document;
}
