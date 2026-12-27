// Copyright (c) Choreo contributors

#include "choreo/trajectory/Trajectory.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <wpi/math/system/NumericalIntegration.hpp>
#include <wpi/system/Errors.hpp>
#include <wpi/util/json.hpp>

#include "choreo/util/TrajSchemaVersion.hpp"

namespace {

double ReadNumber(const wpi::util::json& value, std::string_view field) {
  if (!value.is_number() || !std::isfinite(value.get_number())) {
    throw std::invalid_argument(std::string{field} +
                                " must be a finite number");
  }
  return value.get_number();
}

int ReadInteger(const wpi::util::json& value, std::string_view field) {
  if (value.is_int()) {
    auto number = value.get_int();
    if (number >= std::numeric_limits<int>::min() &&
        number <= std::numeric_limits<int>::max()) {
      return static_cast<int>(number);
    }
  } else if (value.is_uint() &&
             value.get_uint() <= std::numeric_limits<int>::max()) {
    return static_cast<int>(value.get_uint());
  }
  throw std::invalid_argument(std::string{field} + " must be an integer");
}

void ValidateSample(const wpi::util::json& sample, bool differential) {
  ReadNumber(sample.at("time"), "time");
  const auto& pose = sample.at("pose");
  ReadNumber(pose.at("translation").at("x"), "pose x");
  ReadNumber(pose.at("translation").at("y"), "pose y");
  ReadNumber(pose.at("rotation").at("radians"), "pose rotation");
  const auto& velocity = sample.at("velocity");
  ReadNumber(velocity.at("vx"), "velocity vx");
  ReadNumber(velocity.at("vy"), "velocity vy");
  ReadNumber(velocity.at("omega"), "velocity omega");
  const auto& acceleration = sample.at("acceleration");
  ReadNumber(acceleration.at("ax"), "acceleration ax");
  ReadNumber(acceleration.at("ay"), "acceleration ay");
  ReadNumber(acceleration.at("alpha"), "acceleration alpha");
  if (differential) {
    ReadNumber(sample.at("leftVelocity"), "left velocity");
    ReadNumber(sample.at("rightVelocity"), "right velocity");
  }
}

template <choreo::TrajectorySample SampleType>
void ReadTrajectory(const wpi::util::json& document,
                    choreo::Trajectory<SampleType>& trajectory) {
  constexpr bool differential =
      std::same_as<SampleType, wpi::math::DifferentialSample>;
  choreo::Trajectory<SampleType> result;
  result.name = document.at("name").get_string();
  if (ReadNumber(document.at("version"), "version") !=
      choreo::kTrajSchemaVersion) {
    throw std::invalid_argument(result.name + ".traj: Wrong version");
  }
  const auto& output = document.at("output");
  std::string_view sampleType = output.at("sampleType").get_string();
  if (sampleType != (differential ? "Differential" : "Holonomic")) {
    throw std::invalid_argument(result.name + ".traj: Unexpected sample type");
  }
  for (const auto& raw : output.at("trajectory").at("samples").get_array()) {
    ValidateSample(raw, differential);
    result.samples.push_back(raw.get<SampleType>());
  }
  if (result.samples.size() < 2 ||
      result.samples.size() > std::numeric_limits<int>::max() ||
      result.samples.front().time != 0_s) {
    throw std::invalid_argument(result.name + ".traj: Invalid samples");
  }
  for (size_t i = 1; i < result.samples.size(); ++i) {
    if (result.samples[i - 1].time > result.samples[i].time) {
      throw std::invalid_argument(result.name +
                                  ".traj: Invalid sample timestamps");
    }
  }

  const auto& intervals = output.at("intervals").get_array();
  if (intervals.empty()) {
    throw std::invalid_argument(result.name + ".traj: No interval counts");
  }
  std::vector<int> waypointIndices{0};
  size_t count = 0;
  for (const auto& interval : intervals) {
    int value = ReadInteger(interval, "interval count");
    if (value < 1 ||
        static_cast<size_t>(value) > result.samples.size() - 1 - count) {
      throw std::invalid_argument(result.name +
                                  ".traj: Invalid interval counts");
    }
    count += value;
    waypointIndices.push_back(static_cast<int>(count));
  }
  if (count + 1 != result.samples.size()) {
    throw std::invalid_argument(result.name +
                                ".traj: Interval counts do not match samples");
  }
  const auto& waypointTimes = output.at("waypoints").get_array();
  if (waypointTimes.size() != waypointIndices.size()) {
    throw std::invalid_argument(result.name +
                                ".traj: Invalid waypoint timestamps");
  }
  for (size_t i = 0; i < waypointIndices.size(); ++i) {
    if (ReadNumber(waypointTimes[i], "waypoint time") !=
        result.samples[waypointIndices[i]].time.value()) {
      throw std::invalid_argument(
          result.name + ".traj: Waypoint timestamps do not match samples");
    }
  }
  for (const auto& split : output.at("splits").get_array()) {
    result.splits.push_back(ReadInteger(split, "split"));
  }
  if (result.splits.empty() || result.splits.front() != 0) {
    result.splits.insert(result.splits.begin(), 0);
  }
  for (size_t i = 0; i < result.splits.size(); ++i) {
    int split = result.splits[i];
    if (std::find(waypointIndices.begin(), waypointIndices.end() - 1, split) ==
            waypointIndices.end() - 1 ||
        (i > 0 && result.splits[i - 1] >= split)) {
      throw std::invalid_argument(result.name + ".traj: Invalid split indices");
    }
  }

  for (const auto& raw : document.at("events").get_array()) {
    std::string eventName = raw.at("name").get_string();
    auto isWhitespace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    if (eventName.empty() || isWhitespace(eventName.front()) ||
        isWhitespace(eventName.back())) {
      throw std::invalid_argument(result.name + ".traj: Invalid event name");
    }
    const auto& enabled = raw.at("enabled");
    if (!enabled.is_bool()) {
      throw std::invalid_argument(result.name +
                                  ".traj: Invalid event enabled flag");
    }
    if (!enabled.get_bool()) {
      continue;
    }
    const auto& from = raw.at("from");
    const auto& anchor = from.at("targetTime");
    const auto& offset = from.at("offset").at("val");
    if (anchor.is_null() || offset.is_null()) {
      WPILIB_ReportWarning("{}: Skipping unresolved event {}", result.name,
                           eventName);
      continue;
    }
    double time =
        ReadNumber(anchor, "event anchor") + ReadNumber(offset, "event offset");
    if (!std::isfinite(time)) {
      throw std::invalid_argument(result.name +
                                  ".traj: Invalid event timestamp");
    }
    if (time >= result.samples.front().time.value() &&
        time <= result.samples.back().time.value()) {
      result.events.push_back({wpi::units::second_t{time}, eventName});
    }
  }
  trajectory = std::move(result);
}

}  // namespace

// WPILib 2027.1 beta's differential interpolator has an invalid Eigen
// initializer.
wpi::math::DifferentialSample choreo::detail::InterpolateDifferential(
    const wpi::math::DifferentialSample& start,
    const wpi::math::DifferentialSample& end, double fraction) {
  double duration = (end.time - start.time).value();
  double elapsed = duration * fraction;
  Eigen::Vector<double, 6> initial;
  initial << start.pose.X().value(), start.pose.Y().value(),
      start.pose.Rotation().Radians().value(), start.leftVelocity.value(),
      start.rightVelocity.value(), start.velocity.omega.value();
  Eigen::Vector<double, 3> acceleration;
  acceleration << (end.leftVelocity - start.leftVelocity).value() / duration,
      (end.rightVelocity - start.rightVelocity).value() / duration,
      (end.velocity.omega - start.velocity.omega).value() / duration;
  auto dynamics = [](const Eigen::Vector<double, 6>& state,
                     const Eigen::Vector<double, 3>& input) {
    double speed = (state[3] + state[4]) / 2.0;
    Eigen::Vector<double, 6> derivative;
    derivative << speed * std::cos(state[2]), speed * std::sin(state[2]),
        state[5], input[0], input[1], input[2];
    return derivative;
  };
  auto state = wpi::math::RKDP(dynamics, initial, acceleration,
                               wpi::units::second_t{elapsed});
  wpi::math::Rotation2d heading{wpi::units::radian_t{state[2]}};
  double speed = (state[3] + state[4]) / 2.0;
  return {
      start.time + wpi::units::second_t{elapsed},
      wpi::math::Pose2d{wpi::units::meter_t{state[0]},
                        wpi::units::meter_t{state[1]}, heading},
      wpi::math::ChassisVelocities{
          wpi::units::meters_per_second_t{speed * std::cos(state[2])},
          wpi::units::meters_per_second_t{speed * std::sin(state[2])},
          wpi::units::radians_per_second_t{state[5]}},
      wpi::math::ChassisAccelerations{
          start.acceleration.ax +
              (end.acceleration.ax - start.acceleration.ax) * fraction,
          start.acceleration.ay +
              (end.acceleration.ay - start.acceleration.ay) * fraction,
          start.acceleration.alpha +
              (end.acceleration.alpha - start.acceleration.alpha) * fraction},
      wpi::units::meters_per_second_t{state[3]},
      wpi::units::meters_per_second_t{state[4]}};
}

void choreo::from_json(const wpi::util::json& json,
                       Trajectory<wpi::math::HolonomicSample>& trajectory) {
  ReadTrajectory(json, trajectory);
}

void choreo::from_json(const wpi::util::json& json,
                       Trajectory<wpi::math::DifferentialSample>& trajectory) {
  ReadTrajectory(json, trajectory);
}
