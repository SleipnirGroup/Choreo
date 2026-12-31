// Copyright (c) TrajoptLib contributors

#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <trajopt/geometry/pose2.hpp>
#include <trajopt/geometry/rotation2.hpp>
#include <trajopt/geometry/translation2.hpp>
#include <trajopt/mecanum_trajectory_generator.hpp>

using Catch::Matchers::WithinAbs;

namespace {

const trajopt::MecanumDrivetrain ideal_drivetrain{
    // kg
    .mass = 15,
    // kg-m²
    .moi = 0.5,
    // m
    .wheel_radius = 0.048,
    // rad/s
    .wheel_max_angular_velocity = 40,
    // N-m
    .wheel_max_torque = 2,
    // unitless
    .wheel_cof = 1.0,
    // unitless
    .strafe_efficiency = 1.0,
    // m
    .wheels = {{+0.17, +0.19}, {+0.17, -0.19}, {-0.17, +0.19}, {-0.17, -0.19}}};

trajopt::MecanumSolution generate(
    const trajopt::Pose2d& start, const trajopt::Pose2d& end,
    const trajopt::MecanumDrivetrain& drivetrain = ideal_drivetrain) {
  trajopt::MecanumPathBuilder path;
  path.set_drivetrain(drivetrain);
  path.pose_wpt(0, start);
  path.pose_wpt(1, end);
  path.wpt_linear_velocity_max_magnitude(0, 0.0);
  path.wpt_linear_velocity_max_magnitude(1, 0.0);
  path.wpt_angular_velocity_max_magnitude(0, 0.0);
  path.wpt_angular_velocity_max_magnitude(1, 0.0);
  path.set_control_interval_counts({40});

  trajopt::MecanumTrajectoryGenerator generator{path};
  auto solution = generator.generate();
  REQUIRE(solution.has_value());
  return solution.value();
}

double total_time(const trajopt::MecanumSolution& solution) {
  return std::accumulate(solution.dt.begin(), solution.dt.end(), 0.0);
}

// Checks every sample against the mecanum wheel model
void check_wheel_physics(
    const trajopt::MecanumSolution& solution,
    const trajopt::MecanumDrivetrain& drivetrain = ideal_drivetrain) {
  constexpr double tolerance = 1e-3;

  const double v_max =
      drivetrain.wheel_radius * drivetrain.wheel_max_angular_velocity;
  const double wheel_max_force =
      drivetrain.wheel_max_torque / drivetrain.wheel_radius;
  const double wheel_max_friction_force =
      drivetrain.wheel_cof * drivetrain.mass * 9.8 / drivetrain.wheels.size();

  for (size_t index = 0; index < solution.x.size(); ++index) {
    trajopt::Rotation2d θ{solution.thetacos[index], solution.thetasin[index]};
    auto v_wrt_robot =
        trajopt::Translation2d{solution.vx[index], solution.vy[index]}
            .rotate_by(-θ);

    for (size_t wheel_index = 0; wheel_index < drivetrain.wheels.size();
         ++wheel_index) {
      const auto& translation = drivetrain.wheels[wheel_index];
      const double s = -std::copysign(1.0, translation.x() * translation.y());
      trajopt::Translation2d d{1.0, s};
      trajopt::Translation2d e{1.0, drivetrain.strafe_efficiency * s};

      auto F_wrt_robot =
          trajopt::Translation2d{solution.wheel_fx[index][wheel_index],
                                 solution.wheel_fy[index][wheel_index]}
              .rotate_by(-θ);
      trajopt::Translation2d v_wheel_wrt_robot{
          v_wrt_robot.x() - translation.y() * solution.omega[index],
          v_wrt_robot.y() + translation.x() * solution.omega[index]};

      // Force is parallel to the force direction
      CHECK_THAT(e.cross(F_wrt_robot), WithinAbs(0.0, tolerance));

      // Motor torque and friction limits
      CHECK(std::abs(F_wrt_robot.x()) <= wheel_max_force + tolerance);
      CHECK(F_wrt_robot.norm() <= wheel_max_friction_force + tolerance);

      // Wheel rim speed limit
      CHECK(std::abs(d.dot(v_wheel_wrt_robot)) <= v_max + tolerance);
    }
  }
}

}  // namespace

TEST_CASE("MecanumTrajectoryGenerator - Forward",
          "[MecanumTrajectoryGenerator]") {
  auto solution = generate({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
  CHECK_THAT(solution.x.back(), WithinAbs(1.0, 1e-4));
  check_wheel_physics(solution);
}

TEST_CASE("MecanumTrajectoryGenerator - Strafe",
          "[MecanumTrajectoryGenerator]") {
  auto solution = generate({0.0, 0.0, 0.0}, {0.0, 1.0, 0.0});
  CHECK_THAT(solution.y.back(), WithinAbs(1.0, 1e-4));
  check_wheel_physics(solution);
}

TEST_CASE("MecanumTrajectoryGenerator - Translate while rotating",
          "[MecanumTrajectoryGenerator]") {
  auto solution = generate({0.0, 0.0, 0.0}, {1.5, 0.5, std::numbers::pi / 2});
  check_wheel_physics(solution);
}

TEST_CASE("MecanumTrajectoryGenerator - Diagonal is slower than forward",
          "[MecanumTrajectoryGenerator]") {
  auto forward = generate({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
  auto diagonal = generate(
      {0.0, 0.0, 0.0}, {std::numbers::sqrt2 / 2, std::numbers::sqrt2 / 2, 0.0});
  CHECK(total_time(diagonal) > total_time(forward) * 1.1);
}

TEST_CASE("MecanumTrajectoryGenerator - Ideal strafe matches forward",
          "[MecanumTrajectoryGenerator]") {
  auto forward = generate({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
  auto strafe = generate({0.0, 0.0, 0.0}, {0.0, 1.0, 0.0});
  CHECK_THAT(total_time(strafe), WithinAbs(total_time(forward), 1e-3));
}

TEST_CASE("MecanumTrajectoryGenerator - Strafe efficiency slows strafing",
          "[MecanumTrajectoryGenerator]") {
  auto lossy_drivetrain = ideal_drivetrain;
  lossy_drivetrain.strafe_efficiency = 0.5;

  auto forward = generate({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, lossy_drivetrain);
  auto strafe = generate({0.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, lossy_drivetrain);
  check_wheel_physics(strafe, lossy_drivetrain);

  CHECK(total_time(forward) <=
        total_time(generate({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0})) + 1e-3);
  CHECK(total_time(strafe) > total_time(forward) * 1.1);
}
