// Copyright (c) Choreo contributors

#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <wpi/math/trajectory/HolonomicTrajectory.hpp>
#include <wpi/units/time.hpp>
#include <wpi/util/json.hpp>

#include "choreo/trajectory/EventMarker.hpp"
#include "choreo/trajectory/TrajectorySample.hpp"
#include "choreo/util/AllianceFlipperUtil.hpp"

namespace choreo {

namespace detail {

wpi::math::DifferentialSample InterpolateDifferential(
    const wpi::math::DifferentialSample& start,
    const wpi::math::DifferentialSample& end, double fraction);

template <TrajectorySample SampleType, typename Flipper>
SampleType TransformSample(const SampleType& sample, Flipper flipper) {
  double xSign = flipper.FlipX(1_m).value();
  double ySign = flipper.FlipY(1_m).value();
  double angularSign = xSign * ySign;
  auto result = sample;
  result.pose = wpi::math::Pose2d{
      flipper.FlipX(sample.pose.X()), flipper.FlipY(sample.pose.Y()),
      wpi::math::Rotation2d{
          flipper.FlipHeading(sample.pose.Rotation().Radians())}};
  result.velocity = {xSign * sample.velocity.vx, ySign * sample.velocity.vy,
                     angularSign * sample.velocity.omega};
  result.acceleration = {xSign * sample.acceleration.ax,
                         ySign * sample.acceleration.ay,
                         angularSign * sample.acceleration.alpha};
  if constexpr (std::same_as<SampleType, wpi::math::DifferentialSample>) {
    if (angularSign < 0) {
      std::swap(result.leftVelocity, result.rightVelocity);
    }
  }
  return result;
}

}  // namespace detail

/// A trajectory loaded from Choreo.
///
/// @tparam SampleType WPILib DifferentialSample or HolonomicSample.
template <TrajectorySample SampleType>
class Trajectory {
 public:
  /// Constructs a Trajectory with defaults
  Trajectory() = default;

  /// Constructs a Trajectory with the specified parameters.
  ///
  /// @param name The name of the trajectory.
  /// @param samples The samples of the trajectory.
  /// @param splits The indices of the splits in the trajectory.
  /// @param events The events in the trajectory.
  Trajectory(std::string_view name, std::vector<SampleType> samples,
             std::vector<int> splits, std::vector<EventMarker> events)
      : name{name},
        samples{std::move(samples)},
        splits{std::move(splits)},
        events{std::move(events)} {}

  /// Returns this trajectory, mirrored to the other alliance.
  ///
  /// @return this trajectory, mirrored to the other alliance.
  Trajectory<SampleType> MirrorX() const {
    std::vector<SampleType> mirroredStates;
    for (const auto& state : samples) {
      mirroredStates.push_back(
          detail::TransformSample(state, util::MirroredFlipper{}));
    }
    return Trajectory<SampleType>(name, mirroredStates, std::vector(splits),
                                  std::vector(events));
  }

  /// Returns this trajectory, mirrored left-to-right across the field from the
  /// driver's perspective.
  ///
  /// @return this trajectory, mirrored left-to-right across the field from the
  /// driver's perspective.
  Trajectory<SampleType> MirrorY() const {
    std::vector<SampleType> mirroredStates;
    for (const auto& state : samples) {
      mirroredStates.push_back(
          detail::TransformSample(state, util::MirroredYFlipper{}));
    }
    return Trajectory<SampleType>(name, mirroredStates, std::vector(splits),
                                  std::vector(events));
  }

  /// Returns this trajectory, rotated 180 degrees around the center of the
  /// field.
  ///
  /// @return this trajectory, rotated 180 degrees around the center of the
  /// field.
  Trajectory<SampleType> RotateAround() const {
    std::vector<SampleType> mirroredStates;
    for (const auto& state : samples) {
      mirroredStates.push_back(
          detail::TransformSample(state, util::RotateAroundFlipper{}));
    }
    return Trajectory<SampleType>(name, mirroredStates, std::vector(splits),
                                  std::vector(events));
  }

  /// Returns the first SampleType in the trajectory.
  ///
  /// Will return an empty optional if the trajectory is empty
  ///
  /// @param mirrorForRedAlliance whether or not to return the sample as
  ///     mirrored across the field
  /// @return The first sample in the trajectory.
  std::optional<SampleType> GetInitialSample(
      bool mirrorForRedAlliance = false) const {
    if (samples.size() == 0) {
      return {};
    }
    return mirrorForRedAlliance
               ? detail::TransformSample(samples.front(),
                                         util::GetFlipperForYear())
               : samples.front();
  }

  /// Returns the last SampleType in the trajectory.
  ///
  /// Will return an empty optional if the trajectory is empty
  ///
  /// @param mirrorForRedAlliance whether or not to return the sample as
  ///     mirrored across the field
  /// @return The last sample in the trajectory.
  std::optional<SampleType> GetFinalSample(
      bool mirrorForRedAlliance = false) const {
    if (samples.size() == 0) {
      return {};
    }
    return mirrorForRedAlliance ? detail::TransformSample(
                                      samples.back(), util::GetFlipperForYear())
                                : samples.back();
  }

  /// Return an interpolated sample of the trajectory at the given timestamp.
  ///
  /// This function will return an empty optional if the trajectory is empty.
  ///
  /// @tparam Year The field year. Defaults to the current year.
  /// @param timestamp The timestamp of this sample relative to the beginning of
  ///     the trajectory.
  /// @param mirrorForRedAlliance whether or not to return the sample mirrored.
  /// @return The SampleType at the given time.
  template <int Year = util::kDefaultYear>
  std::optional<SampleType> SampleAt(wpi::units::second_t timestamp,
                                     bool mirrorForRedAlliance = false) const {
    if (auto state = SampleInternal(timestamp)) {
      return mirrorForRedAlliance ? detail::TransformSample(
                                        *state, util::GetFlipperForYear<Year>())
                                  : *state;
    } else {
      return {};
    }
  }

  /// Returns the first Pose in the trajectory.
  ///
  /// Will return an empty optional if the trajectory is empty
  ///
  /// @tparam Year The field year. Defaults to the current year.
  /// @param mirrorForRedAlliance whether or not to return the Pose mirrored.
  /// @return The first Pose in the trajectory.
  template <int Year = util::kDefaultYear>
  std::optional<wpi::math::Pose2d> GetInitialPose(
      bool mirrorForRedAlliance = false) const {
    if (samples.size() == 0) {
      return {};
    }
    if (mirrorForRedAlliance) {
      return detail::TransformSample(samples.front(),
                                     util::GetFlipperForYear<Year>())
          .pose;
    } else {
      return samples.front().pose;
    }
  }

  /// Returns the last Pose in the trajectory.
  ///
  /// Will return an empty optional if the trajectory is empty
  ///
  /// @tparam Year The field year. Defaults to the current year.
  /// @param mirrorForRedAlliance whether or not to return the Pose mirrored.
  /// @return The last Pose in the trajectory.
  template <int Year = util::kDefaultYear>
  std::optional<wpi::math::Pose2d> GetFinalPose(
      bool mirrorForRedAlliance = false) const {
    if (samples.size() == 0) {
      return {};
    }
    if (mirrorForRedAlliance) {
      return detail::TransformSample(samples.back(),
                                     util::GetFlipperForYear<Year>())
          .pose;
    } else {
      return samples.back().pose;
    }
  }

  /// The total time the trajectory will take to follow
  ///
  /// @return The total time the trajectory will take to follow, if empty will
  ///     return 0 seconds.
  wpi::units::second_t GetTotalTime() const {
    if (samples.size() == 0) {
      return 0_s;
    }
    return samples.back().time;
  }

  /// Returns the vector of poses corresponding to the trajectory.
  ///
  /// @return the vector of poses corresponding to the trajectory.
  std::vector<wpi::math::Pose2d> GetPoses() const {
    std::vector<wpi::math::Pose2d> poses;
    for (const auto& sample : samples) {
      poses.push_back(sample.pose);
    }
    return poses;
  }

  /// Returns this trajectory, mirrored across the field midline.
  ///
  /// @tparam Year The field year. Defaults to the current year.
  /// @return this trajectory, mirrored across the field midline.
  template <int Year = util::kDefaultYear>
  Trajectory<SampleType> Flipped() const {
    std::vector<SampleType> flippedStates;
    for (const auto& state : samples) {
      flippedStates.push_back(
          detail::TransformSample(state, util::GetFlipperForYear<Year>()));
    }
    return Trajectory<SampleType>(name, flippedStates, std::vector(splits),
                                  std::vector(events));
  }

  /// Returns a vector of all events with the given name in the trajectory.
  ///
  /// @param eventName The name of the event.
  /// @return A vector of all events with the given name in the trajectory, if
  ///     no events are found, an empty vector is returned.
  std::vector<EventMarker> GetEvents(std::string_view eventName) const {
    std::vector<EventMarker> matchingEvents;
    for (const auto& event : events) {
      if (event.event == eventName) {
        matchingEvents.push_back(event);
      }
    }
    return matchingEvents;
  }

  /// Returns a choreo trajectory that represents the split of the trajectory at
  /// the given index.
  ///
  /// @param splitIndex the index of the split trajectory to return.
  /// @return a choreo trajectory that represents the split of the trajectory at
  ///     the given index.
  std::optional<Trajectory<SampleType>> GetSplit(int splitIndex) const {
    // Assumption: splits[splitIndex] is a valid index of samples.
    if (splitIndex < 0 || static_cast<size_t>(splitIndex) >= splits.size()) {
      return std::nullopt;
    }

    int start = splits[splitIndex];
    if (start < 0 || static_cast<size_t>(start) >= samples.size()) {
      throw std::invalid_argument("Invalid trajectory split indices");
    }
    size_t end = samples.size();
    if (static_cast<size_t>(splitIndex) + 1 < splits.size()) {
      int next = splits[splitIndex + 1];
      if (next <= start || static_cast<size_t>(next) >= samples.size()) {
        throw std::invalid_argument("Invalid trajectory split indices");
      }
      end = static_cast<size_t>(next) + 1;
    }
    auto sublist =
        std::vector<SampleType>(samples.begin() + start, samples.begin() + end);
    // Empty section should not be achievable (would mean malformed splits
    // array), but is handled for safety
    if (sublist.size() == 0) {
      return Trajectory<SampleType>{
          name + "[" + std::to_string(splitIndex) + "]", {}, {}, {}};
    }
    // Now we know sublist.size() >= 1
    wpi::units::second_t startTime = sublist.front().time;
    wpi::units::second_t endTime = sublist.back().time;

    auto offsetSamples =
        sublist | std::views::transform([startTime](const SampleType& s) {
          auto sample = s;
          sample.time -= startTime;
          return sample;
        });

    auto filteredEvents =
        events | std::views::filter([startTime, endTime](const auto& e) {
          return e.timestamp >= startTime && e.timestamp <= endTime;
        }) |
        std::views::transform(
            [startTime](const auto& e) { return e.OffsetBy(-startTime); });

    return Trajectory<SampleType>{
        name + "[" + std::to_string(splitIndex) + "]",
        std::vector<SampleType>(offsetSamples.begin(), offsetSamples.end()),
        {},
        std::vector<EventMarker>(filteredEvents.begin(), filteredEvents.end())};
  }

  /// Trajectory equality operator.
  ///
  /// @param other The other trajectory.
  /// @return True for equality.
  bool operator==(const Trajectory<SampleType>& other) const {
    if (name != other.name) {
      return false;
    }

    if (samples.size() != other.samples.size()) {
      return false;
    }
    if (!std::equal(samples.begin(), samples.end(), other.samples.begin())) {
      return false;
    }

    if (splits != other.splits) {
      return false;
    }

    if (events.size() != other.events.size()) {
      return false;
    }
    if (!std::equal(events.begin(), events.end(), other.events.begin())) {
      return false;
    }

    return true;
  }

  /// The name of the trajectory
  std::string name;

  /// The vector of samples in the trajectory
  std::vector<SampleType> samples;

  /// The waypoints indexes where the trajectory is split
  std::vector<int> splits;

  /// A vector of all of the events in the trajectory
  std::vector<EventMarker> events;

 private:
  std::optional<SampleType> SampleInternal(
      wpi::units::second_t timestamp) const {
    if (samples.size() == 0) {
      return {};
    }
    if (samples.size() == 1) {
      return samples[0];
    }
    if (timestamp <= samples[0].time) {
      return GetInitialSample();
    }
    if (timestamp >= GetTotalTime()) {
      return GetFinalSample();
    }

    auto upper =
        std::ranges::upper_bound(samples, timestamp, {}, &SampleType::time);
    if (upper == samples.end()) {
      return samples.back();
    }
    const auto& behind = *std::prev(upper);
    if (behind.time == timestamp) {
      return behind;
    }
    double fraction = (timestamp - behind.time) / (upper->time - behind.time);
    if constexpr (std::same_as<SampleType, wpi::math::DifferentialSample>) {
      return detail::InterpolateDifferential(behind, *upper, fraction);
    } else {
      static const wpi::math::HolonomicTrajectory interpolator{
          std::vector<wpi::math::HolonomicSample>{
              wpi::math::HolonomicSample{}}};
      return interpolator.Interpolate(behind, *upper, fraction);
    }
  }
};

void from_json(const wpi::util::json& json,
               Trajectory<wpi::math::HolonomicSample>& trajectory);

void from_json(const wpi::util::json& json,
               Trajectory<wpi::math::DifferentialSample>& trajectory);

}  // namespace choreo
