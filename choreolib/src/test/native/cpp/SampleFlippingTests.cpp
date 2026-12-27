// Copyright (c) Choreo contributors

#include <numbers>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <wpi/math/trajectory/DifferentialSample.hpp>
#include <wpi/math/trajectory/HolonomicSample.hpp>

#include "choreo/trajectory/Trajectory.hpp"
#include "choreo/util/AllianceFlipperUtil.hpp"

using namespace choreo;

TEST_CASE("Alliance transforms use the centered field frame") {
  constexpr auto halfLength = util::fieldLength / 2;
  constexpr auto halfWidth = util::fieldWidth / 2;
  CHECK(util::MirroredFlipper::FlipX(halfLength) == -halfLength);
  CHECK(util::MirroredFlipper::FlipY(halfWidth) == halfWidth);
  CHECK(util::MirroredYFlipper::FlipX(halfLength) == halfLength);
  CHECK(util::MirroredYFlipper::FlipY(halfWidth) == -halfWidth);
  CHECK(util::RotateAroundFlipper::FlipX(halfLength) == -halfLength);
  CHECK(util::RotateAroundFlipper::FlipY(halfWidth) == -halfWidth);
  CHECK(util::RotateAroundFlipper::FlipX(0_m) == 0_m);
  CHECK(util::RotateAroundFlipper::FlipY(0_m) == 0_m);
  CHECK(util::RotateAroundFlipper::FlipHeading(0_rad) ==
        wpi::units::radian_t{std::numbers::pi});
}

TEST_CASE("WPILib samples transform their pose, motion and wheel velocities") {
  wpi::math::DifferentialSample sample{
      0_s,
      wpi::math::Pose2d{1_m, 2_m, wpi::math::Rotation2d{0.7_rad}},
      wpi::math::ChassisVelocities{3_mps, 4_mps, 5_rad_per_s},
      wpi::math::ChassisAccelerations{6_mps_sq, 7_mps_sq, 8_rad_per_s_sq},
      9_mps,
      10_mps};
  Trajectory<wpi::math::DifferentialSample> trajectory{
      "test", {sample}, {}, {}};
  auto x = trajectory.MirrorX().samples.front();
  auto y = trajectory.MirrorY().samples.front();
  auto rotated = trajectory.RotateAround().samples.front();

  CHECK(x.pose.X() == -1_m);
  CHECK(x.pose.Y() == 2_m);
  CHECK(x.pose.Rotation().Radians().value() ==
        Catch::Approx(std::numbers::pi - 0.7));
  CHECK(x.velocity.vx == -3_mps);
  CHECK(x.velocity.vy == 4_mps);
  CHECK(x.velocity.omega == -5_rad_per_s);
  CHECK(x.acceleration.ax == -6_mps_sq);
  CHECK(x.acceleration.ay == 7_mps_sq);
  CHECK(x.acceleration.alpha == -8_rad_per_s_sq);
  CHECK(x.leftVelocity == 10_mps);
  CHECK(x.rightVelocity == 9_mps);
  CHECK(y.pose.X() == 1_m);
  CHECK(y.pose.Y() == -2_m);
  CHECK(y.leftVelocity == 10_mps);
  CHECK(y.rightVelocity == 9_mps);
  CHECK(rotated.pose.X() == -1_m);
  CHECK(rotated.pose.Y() == -2_m);
  CHECK(rotated.velocity.omega == 5_rad_per_s);
  CHECK(rotated.leftVelocity == 9_mps);
  CHECK(rotated.rightVelocity == 10_mps);
  CHECK(trajectory.MirrorX().MirrorX().samples.front() == sample);
  CHECK(trajectory.MirrorY().MirrorY().samples.front() == sample);
  CHECK(trajectory.Flipped<2024>().samples.front() == x);
  CHECK(trajectory.Flipped<2026>().samples.front() == rotated);

  wpi::math::HolonomicSample holonomic{sample.time, sample.pose,
                                       sample.velocity, sample.acceleration};
  Trajectory<wpi::math::HolonomicSample> holonomicTrajectory{
      "test", {holonomic}, {}, {}};
  auto transformed = holonomicTrajectory.MirrorX().samples.front();
  CHECK(transformed.velocity.vx == -3_mps);
  CHECK(transformed.velocity.vy == 4_mps);
  CHECK(transformed.velocity.omega == -5_rad_per_s);
}
