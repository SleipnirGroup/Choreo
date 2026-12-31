// Copyright (c) TrajoptLib contributors

#include <vector>

#include <Eigen/Geometry>
#include <catch2/catch_test_macros.hpp>
#include <trajopt/differential_trajectory_generator.hpp>

namespace {

/// Returns a pose with the given translation and heading.
Eigen::Isometry2d pose(double x, double y, double heading) {
  return Eigen::Translation2d{x, y} * Eigen::Rotation2Dd{heading};
}

}  // namespace

TEST_CASE("DifferentialPathBuilder - Linear initial guess",
          "[DifferentialPathBuilder]") {
  using namespace trajopt;

  trajopt::DifferentialPathBuilder path{
      {.front = 0.5, .left = 0.5, .right = 0.5, .back = 0.5}};
  path.empty_wpt(0, pose(0.0, 0.0, 0.0));  // at 0

  path.sgmt_initial_guess_points(
      0,
      // from 0 to 1
      std::vector{pose(1.0, 0.0, 0.0), pose(2.0, 0.0, 0.0)});
  path.empty_wpt(1, pose(1.0, 0.0, 0.0));  // at 1

  path.empty_wpt(2, pose(5.0, 0.0, 0.0));  // at 2

  path.set_control_interval_counts({3, 2});

  std::vector<double> result = path.calculate_linear_initial_guess().x;
  std::vector<double> expected = {0.0, 1.0, 2.0, 1.0, 3.0, 5.0};

  CHECK(result == expected);
}
