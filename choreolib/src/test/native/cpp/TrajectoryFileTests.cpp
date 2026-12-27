// Copyright (c) Choreo contributors

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <wpi/util/json.hpp>

#include "choreo/Choreo.hpp"

using namespace choreo;

constexpr std::string_view kTrajectory = R"({
  "name":"Path","version":4,
  "output":{
    "sampleType":"Holonomic","intervals":[1,1],"waypoints":[0,1,2],"splits":[0,1],
    "trajectory":{"samples":[
      {"time":0,"pose":{"translation":{"x":0,"y":0},"rotation":{"radians":0}},
       "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}},
      {"time":1,"pose":{"translation":{"x":1,"y":0},"rotation":{"radians":0}},
       "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}},
      {"time":2,"pose":{"translation":{"x":2,"y":0},"rotation":{"radians":0}},
       "velocity":{"vx":1,"vy":0,"omega":0},"acceleration":{"ax":0,"ay":0,"alpha":0}}
    ]}
  },
  "events":[
    {"name":"Middle","enabled":true,"from":{"targetTime":1,"offset":{"val":0}}},
    {"name":"Offset","enabled":true,"from":{"targetTime":1,"offset":{"val":0.5}}},
    {"name":"Disabled","enabled":false},
    {"name":"Unresolved","enabled":true,"from":{"targetTime":null,"offset":{"val":0}}},
    {"name":"OutOfRange","enabled":true,"from":{"targetTime":2,"offset":{"val":1}}}
  ]
})";

TEST_CASE("Load v4 samples, events and splits") {
  auto trajectory = Choreo::LoadTrajectoryString<wpi::math::HolonomicSample>(
      kTrajectory, "Path");
  REQUIRE(trajectory);
  REQUIRE(trajectory->samples.size() == 3);
  CHECK(trajectory->SampleAt(0.5_s)->pose.X().value() == Catch::Approx(0.5));
  REQUIRE(trajectory->events.size() == 2);
  auto split = trajectory->GetSplit(1);
  REQUIRE(split);
  CHECK(split->samples.front().time == 0_s);
  CHECK(split->GetTotalTime() == 1_s);
  REQUIRE(split->events.size() == 2);
  CHECK(split->events[0].timestamp == 0_s);
  CHECK(split->events[1].timestamp == 0.5_s);
}

TEST_CASE("Reject malformed v4 trajectory output") {
  auto document = wpi::util::json::parse_or_throw(kTrajectory);
  auto checkInvalid = [](const wpi::util::json& json) {
    Trajectory<wpi::math::HolonomicSample> trajectory;
    CHECK_THROWS(from_json(json, trajectory));
  };
  auto badVersion = document;
  badVersion["version"] = 3;
  checkInvalid(badVersion);
  auto badIntervals = document;
  badIntervals["output"]["intervals"][0] = 2;
  checkInvalid(badIntervals);
  auto badTimes = document;
  badTimes["output"]["waypoints"][1] = 1.5;
  checkInvalid(badTimes);
  auto badSplits = document;
  badSplits["output"]["splits"][1] = 2;
  checkInvalid(badSplits);
  auto badType = document;
  badType["output"]["sampleType"] = "Mecanum";
  checkInvalid(badType);
  auto badEvent = document;
  badEvent["events"][0]["enabled"] = "true";
  checkInvalid(badEvent);
  Trajectory<wpi::math::DifferentialSample> differential;
  CHECK_THROWS(from_json(document, differential));
}

TEST_CASE("A failed cached load cannot throw when requesting a split") {
  using Cache = Choreo::TrajectoryCache<wpi::math::HolonomicSample>;
  Cache::Clear();
  CHECK_FALSE(Cache::LoadTrajectory("missing-choreo-test-path"));
  CHECK_FALSE(Cache::LoadTrajectory("missing-choreo-test-path", 0));
  Cache::Clear();
}

TEST_CASE("Load and interpolate differential samples") {
  auto document = wpi::util::json::parse_or_throw(kTrajectory);
  document["output"]["sampleType"] = "Differential";
  for (auto& sample : document["output"]["trajectory"]["samples"].get_array()) {
    sample["leftVelocity"] = 1;
    sample["rightVelocity"] = 1;
  }
  Trajectory<wpi::math::DifferentialSample> trajectory;
  from_json(document, trajectory);
  auto middle = trajectory.SampleAt(0.5_s);
  REQUIRE(middle);
  CHECK(middle->pose.X().value() == Catch::Approx(0.5).margin(1e-6));
  CHECK(middle->leftVelocity == 1_mps);
  CHECK(middle->rightVelocity == 1_mps);
}

TEST_CASE("Differential interpolation handles turns and duplicate timestamps") {
  auto makeSample = [](wpi::units::second_t time, wpi::units::meter_t x,
                       wpi::units::meter_t y, wpi::units::radian_t heading,
                       wpi::units::meters_per_second_squared_t acceleration) {
    return wpi::math::DifferentialSample{
        time,
        wpi::math::Pose2d{x, y, wpi::math::Rotation2d{heading}},
        wpi::math::ChassisVelocities{
            wpi::units::meters_per_second_t{std::cos(heading.value())},
            wpi::units::meters_per_second_t{std::sin(heading.value())},
            1_rad_per_s},
        wpi::math::ChassisAccelerations{acceleration, 0_mps_sq, 0_rad_per_s_sq},
        1_mps,
        1_mps};
  };
  Trajectory<wpi::math::DifferentialSample> trajectory{
      "turn",
      {makeSample(0_s, 0_m, 0_m, 0_rad, 0_mps_sq),
       makeSample(0.5_s, 0_m, 0_m, 0.5_rad, 1_mps_sq),
       makeSample(0.5_s, 2_m, 3_m, 0.5_rad, 1_mps_sq),
       makeSample(1_s, 0_m, 0_m, 1_rad, 2_mps_sq)},
      {0},
      {}};
  auto middle = trajectory.SampleAt(0.25_s);
  REQUIRE(middle);
  CHECK(middle->pose.X().value() == Catch::Approx(std::sin(0.25)).margin(1e-6));
  CHECK(middle->pose.Y().value() ==
        Catch::Approx(1 - std::cos(0.25)).margin(1e-6));
  CHECK(middle->pose.Rotation().Radians().value() == Catch::Approx(0.25));
  CHECK(middle->acceleration.ax.value() == Catch::Approx(0.5));
  CHECK(trajectory.SampleAt(0.5_s)->pose.X() == 2_m);
  CHECK(trajectory
            .SampleAt(
                wpi::units::second_t{std::numeric_limits<double>::quiet_NaN()})
            ->time == 1_s);
}

TEST_CASE("Load actual generator output") {
  const char* holonomic = std::getenv("CHOREO_HOLONOMIC_FIXTURE");
  const char* differential = std::getenv("CHOREO_DIFFERENTIAL_FIXTURE");
  if (!holonomic || !differential) {
    SKIP("Native generator fixtures are not configured");
  }
  auto read = [](const char* path) {
    std::ifstream input{path};
    REQUIRE(input.is_open());
    return std::string{std::istreambuf_iterator<char>{input},
                       std::istreambuf_iterator<char>{}};
  };
  auto swerve = Choreo::LoadTrajectoryString<wpi::math::HolonomicSample>(
      read(holonomic), "swerve");
  auto tank = Choreo::LoadTrajectoryString<wpi::math::DifferentialSample>(
      read(differential), "tank");
  REQUIRE(swerve);
  REQUIRE(tank);
  CHECK(swerve->samples.size() == 11);
  CHECK(tank->samples.size() == 11);
}
