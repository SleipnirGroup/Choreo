// Copyright (c) Choreo contributors

#pragma once

#include <concepts>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

#include <wpi/hal/UsageReporting.hpp>
#include <wpi/system/Errors.hpp>
#include <wpi/system/Filesystem.hpp>
#include <wpi/util/MemoryBuffer.hpp>
#include <wpi/util/json.hpp>

#include "choreo/trajectory/Trajectory.hpp"
#include "choreo/trajectory/TrajectorySample.hpp"
#include "choreo/util/TrajSchemaVersion.hpp"

namespace choreo {

/// A class that handles loading choreo and caching choreo trajectories.
class Choreo {
 public:
  /// Load a trajectory from the deploy directory. Choreolib expects .traj files
  /// to be placed in src/main/deploy/choreo/[trajectoryName].traj.
  ///
  /// @tparam SampleType The type of samples in the trajectory.
  /// @param trajectoryName The path name in Choreo, which matches the file name
  ///     in the deploy directory, file extension is optional.
  /// @return The loaded trajectory, or `empty std::optional` if the trajectory
  ///     could not be loaded.
  template <TrajectorySample SampleType>
  static std::optional<Trajectory<SampleType>> LoadTrajectory(
      std::string_view trajectoryName) {
    if (trajectoryName.ends_with(TRAJECTORY_FILE_EXTENSION)) {
      trajectoryName = trajectoryName.substr(
          0, trajectoryName.size() - TRAJECTORY_FILE_EXTENSION.size());
    }

    std::string trajectoryFileName = std::format(
        "{}/{}{}", CHOREO_DIR, trajectoryName, TRAJECTORY_FILE_EXTENSION);

    auto fileBuffer = wpi::util::MemoryBuffer::GetFile(trajectoryFileName);
    if (!fileBuffer) {
      WPILIB_ReportWarning("Could not find trajectory file: {}",
                           trajectoryName);
      return {};
    }

    try {
      return LoadTrajectoryString<SampleType>(
          std::string{fileBuffer.value()->GetCharBuffer().data(),
                      fileBuffer.value()->size()},
          trajectoryName);
    } catch (const std::exception& ex) {
      WPILIB_ReportWarning("Could not parse trajectory file: {}",
                           trajectoryName);
      WPILIB_ReportWarning("{}", ex.what());
      return {};
    }
    return {};
  }

  /// Load a trajectory from a string.
  ///
  /// @tparam SampleType The type of samples in the trajectory.
  /// @param trajectoryJsonString The JSON string.
  /// @param trajectoryName The path name in Choreo, which matches the file name
  ///     in the deploy directory, file extension is optional.
  /// @return The loaded trajectory, or `empty std::optional` if the trajectory
  ///     could not be loaded.
  template <TrajectorySample SampleType>
  static std::optional<Trajectory<SampleType>> LoadTrajectoryString(
      std::string_view trajectoryJsonString, std::string_view trajectoryName) {
    wpi::util::json json =
        wpi::util::json::parse_or_throw(trajectoryJsonString);
    const auto& version = json.at("version");
    if (!version.is_number() || version.get_number() != kTrajSchemaVersion) {
      throw std::invalid_argument(std::format(
          "{}.traj: Expected version {}", trajectoryName, kTrajSchemaVersion));
    }
    Trajectory<SampleType> trajectory;
    from_json(json, trajectory);
    return trajectory;
  }

  /// A utility for caching loaded trajectories. This allows for loading
  /// trajectories only once, and then reusing them.
  template <TrajectorySample SampleType>
  class TrajectoryCache {
   public:
    /// Load a trajectory from the deploy directory. Choreolib expects .traj
    /// files to be placed in src/main/deploy/choreo/[trajectoryName].traj.
    ///
    /// This method will cache the loaded trajectory and reused it if it is
    /// requested again.
    ///
    /// @param trajectoryName the path name in Choreo, which matches the file
    ///     name in the deploy directory, file extension is optional.
    /// @return the loaded trajectory, or `empty std::optional` if the
    ///     trajectory could not be loaded.
    /// @see Choreo#LoadTrajectory(std::string_view)
    static std::optional<Trajectory<SampleType>> LoadTrajectory(
        std::string_view trajectoryName) {
      if (cache.contains(std::string{trajectoryName})) {
        return cache[std::string{trajectoryName}];
      } else {
        cache[std::string{trajectoryName}] =
            Choreo::LoadTrajectory<SampleType>(trajectoryName);
        return cache[std::string{trajectoryName}];
      }
    }

    /// Load a section of a split trajectory from the deploy directory.
    /// Choreolib expects .traj files to be placed in
    /// src/main/deploy/choreo/[trajectoryName].traj.
    ///
    /// This method will cache the loaded trajectory and reused it if it is
    /// requested again. The trajectory that is split off of will also be
    /// cached.
    ///
    /// @param trajectoryName the path name in Choreo, which matches the file
    ///     name in the deploy directory, file extension is optional.
    /// @param splitIndex the index of the split trajectory to load
    /// @return the loaded trajectory, or `empty std::optional` if the
    ///     trajectory could not be loaded.
    /// @see Choreo#LoadTrajectory(std::string_view)
    static std::optional<Trajectory<SampleType>> LoadTrajectory(
        std::string_view trajectoryName, int splitIndex) {
      std::string key = std::format("{}.:.{}", trajectoryName, splitIndex);

      if (!cache.contains(key)) {
        if (cache.contains(std::string{trajectoryName})) {
          const auto& trajectory = cache.at(std::string{trajectoryName});
          cache[key] =
              trajectory ? trajectory->GetSplit(splitIndex) : std::nullopt;
        } else {
          auto possibleTrajectory = LoadTrajectory(trajectoryName);
          cache[std::string{trajectoryName}] = possibleTrajectory;

          if (possibleTrajectory.has_value()) {
            cache[key] = possibleTrajectory.value().GetSplit(splitIndex);
          }
        }
      }

      return cache[key];
    }

    /// Clears the trajectory cache.
    static void Clear() { cache.clear(); }

   private:
    static inline std::unordered_map<std::string,
                                     std::optional<Trajectory<SampleType>>>
        cache;
  };

 private:
  static constexpr std::string_view TRAJECTORY_FILE_EXTENSION = ".traj";

  static inline const std::string CHOREO_DIR =
      wpi::filesystem::GetDeployDirectory() + "/choreo";

  Choreo();
};

}  // namespace choreo
