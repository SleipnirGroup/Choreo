// Copyright (c) TrajoptLib contributors

#include <vector>

#include <Eigen/Geometry>
#include <catch2/catch_test_macros.hpp>
#include <trajopt/swerve_trajectory_generator.hpp>
#include <trajopt/util/generate_linear_initial_guess.hpp>

namespace {

/// Returns a pose with the given translation and heading.
Eigen::Isometry2d pose(double x, double y, double heading) {
  return Eigen::Translation2d{x, y} * Eigen::Rotation2Dd{heading};
}

}  // namespace

TEST_CASE("generate_linear_initial_guess - Linear initial guess",
          "[TrajoptUtil]") {
  std::vector<std::vector<Eigen::Isometry2d>> initial_guess_points{
      {pose(1, 0, 0)}, {pose(2, 0, 0), pose(3, 0, 0)}, {pose(6, 0, 0)}};
  std::vector<size_t> control_interval_counts{2, 3};
  std::vector<double> expected_x{1, 2, 3, 4, 5, 6};
  auto result = trajopt::generate_linear_initial_guess<trajopt::SwerveSolution>(
      initial_guess_points, control_interval_counts);
  CHECK(expected_x == result.x);
}
