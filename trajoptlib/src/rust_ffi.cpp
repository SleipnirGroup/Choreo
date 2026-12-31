// Copyright (c) TrajoptLib contributors

#include "rust_ffi.hpp"

#include <stdint.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include "trajopt/differential_trajectory_generator.hpp"
#include "trajopt/geometry/pose2.hpp"
#include "trajopt/geometry/translation2.hpp"
#include "trajopt/mecanum_trajectory_generator.hpp"
#include "trajopt/swerve_trajectory_generator.hpp"
#include "trajopt/util/cancellation.hpp"
#include "trajoptlib/src/lib.rs.h"

namespace trajopt::rsffi {

void SwerveTrajectoryGenerator::set_drivetrain(
    const SwerveDrivetrain& drivetrain) {
  std::vector<trajopt::Translation2d> cpp_modules;
  for (const auto& module : drivetrain.modules) {
    cpp_modules.emplace_back(module.x, module.y);
  }

  path_builder.set_drivetrain(trajopt::SwerveDrivetrain{
      drivetrain.mass, drivetrain.moi, drivetrain.wheel_radius,
      drivetrain.wheel_max_angular_velocity, drivetrain.wheel_max_torque,
      drivetrain.wheel_cof, std::move(cpp_modules)});
}

void SwerveTrajectoryGenerator::set_bumpers(double front, double left,
                                            double right, double back) {
  path_builder.set_bumpers(front, left, right, back);
}

void SwerveTrajectoryGenerator::set_control_interval_counts(
    const rust::Vec<size_t> counts) {
  std::vector<size_t> cpp_counts;
  for (const auto& count : counts) {
    cpp_counts.emplace_back(count);
  }

  path_builder.set_control_interval_counts(std::move(cpp_counts));
}

void SwerveTrajectoryGenerator::sgmt_initial_guess_points(
    size_t from_index, const rust::Vec<Pose2d>& guess_points) {
  std::vector<trajopt::Pose2d> cpp_guess_points;
  for (const auto& guess_point : guess_points) {
    cpp_guess_points.emplace_back(guess_point.x, guess_point.y,
                                  guess_point.heading);
  }

  path_builder.sgmt_initial_guess_points(from_index,
                                         std::move(cpp_guess_points));
}

void SwerveTrajectoryGenerator::pose_wpt(size_t index, Pose2d pose) {
  path_builder.pose_wpt(index, {pose.x, pose.y, {pose.heading}});
}

void SwerveTrajectoryGenerator::translation_wpt(size_t index,
                                                Translation2d translation,
                                                double heading_guess) {
  path_builder.translation_wpt(index, {translation.x, translation.y},
                               heading_guess);
}

void SwerveTrajectoryGenerator::empty_wpt(size_t index, Pose2d pose_guess) {
  path_builder.empty_wpt(index,
                         {pose_guess.x, pose_guess.y, pose_guess.heading});
}

void SwerveTrajectoryGenerator::wpt_linear_velocity_direction(size_t index,
                                                              double angle) {
  path_builder.wpt_linear_velocity_direction(index, angle);
}

void SwerveTrajectoryGenerator::wpt_linear_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_velocity_max_magnitude(index, magnitude);
}

void SwerveTrajectoryGenerator::wpt_angular_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_angular_velocity_max_magnitude(index, magnitude);
}

void SwerveTrajectoryGenerator::wpt_linear_acceleration_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_acceleration_max_magnitude(index, magnitude);
}

void SwerveTrajectoryGenerator::wpt_point_at(size_t index,
                                             Translation2d field_point,
                                             double heading_tolerance,
                                             bool flip) {
  path_builder.wpt_point_at(index, {field_point.x, field_point.y},
                            heading_tolerance, flip);
}

void SwerveTrajectoryGenerator::wpt_keep_in_circle(size_t index,
                                                   Translation2d center,
                                                   double radius) {
  path_builder.wpt_keep_in_circle(index, {center.x, center.y}, radius);
}

void SwerveTrajectoryGenerator::wpt_keep_in_polygon(
    size_t index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.wpt_keep_in_polygon(index, cpp_field_points);
}

void SwerveTrajectoryGenerator::wpt_keep_in_lane(
    size_t index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.wpt_keep_in_lane(
      index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void SwerveTrajectoryGenerator::wpt_keep_out_circle(size_t index,
                                                    Translation2d center,
                                                    double radius) {
  path_builder.wpt_keep_out_circle(index, {center.x, center.y}, radius);
}

void SwerveTrajectoryGenerator::sgmt_linear_velocity_direction(
    size_t from_index, size_t to_index, double angle) {
  path_builder.sgmt_linear_velocity_direction(from_index, to_index, angle);
}

void SwerveTrajectoryGenerator::sgmt_linear_velocity_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_velocity_max_magnitude(from_index, to_index,
                                                  magnitude);
}

void SwerveTrajectoryGenerator::sgmt_angular_velocity_max_magnitude(
    size_t from_index, size_t to_index, double angular_velocity) {
  path_builder.sgmt_angular_velocity_max_magnitude(from_index, to_index,
                                                   angular_velocity);
}

void SwerveTrajectoryGenerator::sgmt_linear_acceleration_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_acceleration_max_magnitude(from_index, to_index,
                                                      magnitude);
}

void SwerveTrajectoryGenerator::sgmt_point_at(size_t from_index,
                                              size_t to_index,
                                              Translation2d field_point,
                                              double heading_tolerance,
                                              bool flip) {
  path_builder.sgmt_point_at(from_index, to_index,
                             {field_point.x, field_point.y}, heading_tolerance,
                             flip);
}

void SwerveTrajectoryGenerator::sgmt_keep_in_circle(size_t from_index,
                                                    size_t to_index,
                                                    Translation2d center,
                                                    double radius) {
  path_builder.sgmt_keep_in_circle(from_index, to_index, {center.x, center.y},
                                   radius);
}

void SwerveTrajectoryGenerator::sgmt_keep_in_polygon(
    size_t from_index, size_t to_index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.sgmt_keep_in_polygon(from_index, to_index, cpp_field_points);
}

void SwerveTrajectoryGenerator::sgmt_keep_in_lane(
    size_t from_index, size_t to_index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.sgmt_keep_in_lane(
      from_index, to_index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void SwerveTrajectoryGenerator::sgmt_keep_out_circle(size_t from_index,
                                                     size_t to_index,
                                                     Translation2d center,
                                                     double radius) {
  path_builder.sgmt_keep_out_circle(from_index, to_index, {center.x, center.y},
                                    radius);
}

void SwerveTrajectoryGenerator::add_callback(
    rust::Fn<void(SwerveTrajectory, int64_t)> callback) {
  path_builder.add_callback(
      [=](const trajopt::SwerveSolution& solution, int64_t handle) {
        trajopt::SwerveTrajectory cpp_trajectory{solution};

        rust::Vec<SwerveTrajectorySample> rust_samples;
        for (const auto& cpp_sample : cpp_trajectory.samples) {
          rust::Vec<double> fx;
          std::copy(cpp_sample.module_forces_x.begin(),
                    cpp_sample.module_forces_x.end(), std::back_inserter(fx));

          rust::Vec<double> fy;
          std::copy(cpp_sample.module_forces_y.begin(),
                    cpp_sample.module_forces_y.end(), std::back_inserter(fy));

          rust_samples.push_back(SwerveTrajectorySample{
              cpp_sample.timestamp, cpp_sample.x, cpp_sample.y,
              cpp_sample.heading, cpp_sample.velocity_x, cpp_sample.velocity_y,
              cpp_sample.angular_velocity, cpp_sample.acceleration_x,
              cpp_sample.acceleration_y, cpp_sample.angular_acceleration,
              std::move(fx), std::move(fy)});
        }

        callback(SwerveTrajectory{rust_samples}, handle);
      });
}

SwerveTrajectory SwerveTrajectoryGenerator::generate(bool diagnostics,
                                                     int64_t handle) const {
  trajopt::SwerveTrajectoryGenerator generator{path_builder, handle};
  if (auto sol = generator.generate(diagnostics); sol.has_value()) {
    trajopt::SwerveTrajectory cpp_trajectory{sol.value()};

    rust::Vec<SwerveTrajectorySample> rust_samples;
    for (const auto& cpp_sample : cpp_trajectory.samples) {
      rust::Vec<double> fx;
      std::copy(cpp_sample.module_forces_x.begin(),
                cpp_sample.module_forces_x.end(), std::back_inserter(fx));

      rust::Vec<double> fy;
      std::copy(cpp_sample.module_forces_y.begin(),
                cpp_sample.module_forces_y.end(), std::back_inserter(fy));

      rust_samples.push_back(SwerveTrajectorySample{
          cpp_sample.timestamp, cpp_sample.x, cpp_sample.y, cpp_sample.heading,
          cpp_sample.velocity_x, cpp_sample.velocity_y,
          cpp_sample.angular_velocity, cpp_sample.acceleration_x,
          cpp_sample.acceleration_y, cpp_sample.angular_acceleration,
          std::move(fx), std::move(fy)});
    }

    return SwerveTrajectory{std::move(rust_samples)};
  } else {
    throw sol.error();
  }
}

std::unique_ptr<SwerveTrajectoryGenerator> swerve_trajectory_generator_new() {
  return std::make_unique<SwerveTrajectoryGenerator>();
}

void MecanumTrajectoryGenerator::set_drivetrain(
    const MecanumDrivetrain& drivetrain) {
  std::vector<trajopt::Translation2d> cpp_wheels;
  for (const auto& wheel : drivetrain.wheels) {
    cpp_wheels.emplace_back(wheel.x, wheel.y);
  }

  path_builder.set_drivetrain(trajopt::MecanumDrivetrain{
      drivetrain.mass, drivetrain.moi, drivetrain.wheel_radius,
      drivetrain.wheel_max_angular_velocity, drivetrain.wheel_max_torque,
      drivetrain.wheel_cof, drivetrain.strafe_efficiency,
      std::move(cpp_wheels)});
}

void MecanumTrajectoryGenerator::set_bumpers(double front, double left,
                                             double right, double back) {
  path_builder.set_bumpers(front, left, right, back);
}

void MecanumTrajectoryGenerator::set_control_interval_counts(
    const rust::Vec<size_t> counts) {
  std::vector<size_t> cpp_counts;
  for (const auto& count : counts) {
    cpp_counts.emplace_back(count);
  }

  path_builder.set_control_interval_counts(std::move(cpp_counts));
}

void MecanumTrajectoryGenerator::sgmt_initial_guess_points(
    size_t from_index, const rust::Vec<Pose2d>& guess_points) {
  std::vector<trajopt::Pose2d> cpp_guess_points;
  for (const auto& guess_point : guess_points) {
    cpp_guess_points.emplace_back(guess_point.x, guess_point.y,
                                  guess_point.heading);
  }

  path_builder.sgmt_initial_guess_points(from_index,
                                         std::move(cpp_guess_points));
}

void MecanumTrajectoryGenerator::pose_wpt(size_t index, Pose2d pose) {
  path_builder.pose_wpt(index, {pose.x, pose.y, {pose.heading}});
}

void MecanumTrajectoryGenerator::translation_wpt(size_t index,
                                                 Translation2d translation,
                                                 double heading_guess) {
  path_builder.translation_wpt(index, {translation.x, translation.y},
                               heading_guess);
}

void MecanumTrajectoryGenerator::empty_wpt(size_t index, Pose2d pose_guess) {
  path_builder.empty_wpt(index,
                         {pose_guess.x, pose_guess.y, pose_guess.heading});
}

void MecanumTrajectoryGenerator::wpt_linear_velocity_direction(size_t index,
                                                               double angle) {
  path_builder.wpt_linear_velocity_direction(index, angle);
}

void MecanumTrajectoryGenerator::wpt_linear_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_velocity_max_magnitude(index, magnitude);
}

void MecanumTrajectoryGenerator::wpt_angular_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_angular_velocity_max_magnitude(index, magnitude);
}

void MecanumTrajectoryGenerator::wpt_linear_acceleration_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_acceleration_max_magnitude(index, magnitude);
}

void MecanumTrajectoryGenerator::wpt_point_at(size_t index,
                                              Translation2d field_point,
                                              double heading_tolerance,
                                              bool flip) {
  path_builder.wpt_point_at(index, {field_point.x, field_point.y},
                            heading_tolerance, flip);
}

void MecanumTrajectoryGenerator::wpt_keep_in_circle(size_t index,
                                                    Translation2d center,
                                                    double radius) {
  path_builder.wpt_keep_in_circle(index, {center.x, center.y}, radius);
}

void MecanumTrajectoryGenerator::wpt_keep_in_polygon(
    size_t index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.wpt_keep_in_polygon(index, cpp_field_points);
}

void MecanumTrajectoryGenerator::wpt_keep_in_lane(
    size_t index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.wpt_keep_in_lane(
      index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void MecanumTrajectoryGenerator::wpt_keep_out_circle(size_t index,
                                                     Translation2d center,
                                                     double radius) {
  path_builder.wpt_keep_out_circle(index, {center.x, center.y}, radius);
}

void MecanumTrajectoryGenerator::sgmt_linear_velocity_direction(
    size_t from_index, size_t to_index, double angle) {
  path_builder.sgmt_linear_velocity_direction(from_index, to_index, angle);
}

void MecanumTrajectoryGenerator::sgmt_linear_velocity_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_velocity_max_magnitude(from_index, to_index,
                                                  magnitude);
}

void MecanumTrajectoryGenerator::sgmt_angular_velocity_max_magnitude(
    size_t from_index, size_t to_index, double angular_velocity) {
  path_builder.sgmt_angular_velocity_max_magnitude(from_index, to_index,
                                                   angular_velocity);
}

void MecanumTrajectoryGenerator::sgmt_linear_acceleration_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_acceleration_max_magnitude(from_index, to_index,
                                                      magnitude);
}

void MecanumTrajectoryGenerator::sgmt_point_at(size_t from_index,
                                               size_t to_index,
                                               Translation2d field_point,
                                               double heading_tolerance,
                                               bool flip) {
  path_builder.sgmt_point_at(from_index, to_index,
                             {field_point.x, field_point.y}, heading_tolerance,
                             flip);
}

void MecanumTrajectoryGenerator::sgmt_keep_in_circle(size_t from_index,
                                                     size_t to_index,
                                                     Translation2d center,
                                                     double radius) {
  path_builder.sgmt_keep_in_circle(from_index, to_index, {center.x, center.y},
                                   radius);
}

void MecanumTrajectoryGenerator::sgmt_keep_in_polygon(
    size_t from_index, size_t to_index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.sgmt_keep_in_polygon(from_index, to_index, cpp_field_points);
}

void MecanumTrajectoryGenerator::sgmt_keep_in_lane(
    size_t from_index, size_t to_index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.sgmt_keep_in_lane(
      from_index, to_index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void MecanumTrajectoryGenerator::sgmt_keep_out_circle(size_t from_index,
                                                      size_t to_index,
                                                      Translation2d center,
                                                      double radius) {
  path_builder.sgmt_keep_out_circle(from_index, to_index, {center.x, center.y},
                                    radius);
}

void MecanumTrajectoryGenerator::add_callback(
    rust::Fn<void(MecanumTrajectory, int64_t)> callback) {
  path_builder.add_callback(
      [=](const trajopt::MecanumSolution& solution, int64_t handle) {
        trajopt::MecanumTrajectory cpp_trajectory{solution};

        rust::Vec<MecanumTrajectorySample> rust_samples;
        for (const auto& cpp_sample : cpp_trajectory.samples) {
          rust::Vec<double> fx;
          std::copy(cpp_sample.wheel_forces_x.begin(),
                    cpp_sample.wheel_forces_x.end(), std::back_inserter(fx));

          rust::Vec<double> fy;
          std::copy(cpp_sample.wheel_forces_y.begin(),
                    cpp_sample.wheel_forces_y.end(), std::back_inserter(fy));

          rust_samples.push_back(MecanumTrajectorySample{
              cpp_sample.timestamp, cpp_sample.x, cpp_sample.y,
              cpp_sample.heading, cpp_sample.velocity_x, cpp_sample.velocity_y,
              cpp_sample.angular_velocity, cpp_sample.acceleration_x,
              cpp_sample.acceleration_y, cpp_sample.angular_acceleration,
              std::move(fx), std::move(fy)});
        }

        callback(MecanumTrajectory{rust_samples}, handle);
      });
}

MecanumTrajectory MecanumTrajectoryGenerator::generate(bool diagnostics,
                                                       int64_t handle) const {
  trajopt::MecanumTrajectoryGenerator generator{path_builder, handle};
  if (auto sol = generator.generate(diagnostics); sol.has_value()) {
    trajopt::MecanumTrajectory cpp_trajectory{sol.value()};

    rust::Vec<MecanumTrajectorySample> rust_samples;
    for (const auto& cpp_sample : cpp_trajectory.samples) {
      rust::Vec<double> fx;
      std::copy(cpp_sample.wheel_forces_x.begin(),
                cpp_sample.wheel_forces_x.end(), std::back_inserter(fx));

      rust::Vec<double> fy;
      std::copy(cpp_sample.wheel_forces_y.begin(),
                cpp_sample.wheel_forces_y.end(), std::back_inserter(fy));

      rust_samples.push_back(MecanumTrajectorySample{
          cpp_sample.timestamp, cpp_sample.x, cpp_sample.y, cpp_sample.heading,
          cpp_sample.velocity_x, cpp_sample.velocity_y,
          cpp_sample.angular_velocity, cpp_sample.acceleration_x,
          cpp_sample.acceleration_y, cpp_sample.angular_acceleration,
          std::move(fx), std::move(fy)});
    }

    return MecanumTrajectory{std::move(rust_samples)};
  } else {
    throw sol.error();
  }
}

std::unique_ptr<MecanumTrajectoryGenerator> mecanum_trajectory_generator_new() {
  return std::make_unique<MecanumTrajectoryGenerator>();
}

void DifferentialTrajectoryGenerator::set_drivetrain(
    const DifferentialDrivetrain& drivetrain) {
  path_builder.set_drivetrain(trajopt::DifferentialDrivetrain{
      drivetrain.mass, drivetrain.moi, drivetrain.wheel_radius,
      drivetrain.wheel_max_angular_velocity, drivetrain.wheel_max_torque,
      drivetrain.wheel_cof, drivetrain.trackwidth});
}

void DifferentialTrajectoryGenerator::set_bumpers(double front, double left,
                                                  double right, double back) {
  path_builder.set_bumpers(front, left, right, back);
}

void DifferentialTrajectoryGenerator::set_control_interval_counts(
    const rust::Vec<size_t> counts) {
  std::vector<size_t> cpp_counts;
  for (const auto& count : counts) {
    cpp_counts.emplace_back(count);
  }

  path_builder.set_control_interval_counts(std::move(cpp_counts));
}

void DifferentialTrajectoryGenerator::sgmt_initial_guess_points(
    size_t from_index, const rust::Vec<Pose2d>& guess_points) {
  std::vector<trajopt::Pose2d> cpp_guess_points;
  for (const auto& guess_point : guess_points) {
    cpp_guess_points.emplace_back(guess_point.x, guess_point.y,
                                  guess_point.heading);
  }

  path_builder.sgmt_initial_guess_points(from_index,
                                         std::move(cpp_guess_points));
}

void DifferentialTrajectoryGenerator::pose_wpt(size_t index, Pose2d pose) {
  path_builder.pose_wpt(index, {pose.x, pose.y, pose.heading});
}

void DifferentialTrajectoryGenerator::translation_wpt(size_t index,
                                                      Translation2d translation,
                                                      double heading_guess) {
  path_builder.translation_wpt(index, {translation.x, translation.y},
                               heading_guess);
}

void DifferentialTrajectoryGenerator::empty_wpt(size_t index,
                                                Pose2d pose_guess) {
  path_builder.empty_wpt(index,
                         {pose_guess.x, pose_guess.y, pose_guess.heading});
}

void DifferentialTrajectoryGenerator::wpt_linear_velocity_direction(
    size_t index, double angle) {
  path_builder.wpt_linear_velocity_direction(index, angle);
}

void DifferentialTrajectoryGenerator::wpt_linear_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_velocity_max_magnitude(index, magnitude);
}

void DifferentialTrajectoryGenerator::wpt_angular_velocity_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_angular_velocity_max_magnitude(index, magnitude);
}

void DifferentialTrajectoryGenerator::wpt_linear_acceleration_max_magnitude(
    size_t index, double magnitude) {
  path_builder.wpt_linear_acceleration_max_magnitude(index, magnitude);
}

void DifferentialTrajectoryGenerator::wpt_point_at(size_t index,
                                                   Translation2d field_point,
                                                   double heading_tolerance,
                                                   bool flip) {
  path_builder.wpt_point_at(index, {field_point.x, field_point.y},
                            heading_tolerance, flip);
}

void DifferentialTrajectoryGenerator::wpt_keep_in_circle(size_t index,
                                                         Translation2d center,
                                                         double radius) {
  path_builder.wpt_keep_in_circle(index, {center.x, center.y}, radius);
}

void DifferentialTrajectoryGenerator::wpt_keep_in_polygon(
    size_t index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.wpt_keep_in_polygon(index, cpp_field_points);
}

void DifferentialTrajectoryGenerator::wpt_keep_in_lane(
    size_t index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.wpt_keep_in_lane(
      index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void DifferentialTrajectoryGenerator::wpt_keep_out_circle(size_t index,
                                                          Translation2d center,
                                                          double radius) {
  path_builder.wpt_keep_out_circle(index, {center.x, center.y}, radius);
}

void DifferentialTrajectoryGenerator::sgmt_linear_velocity_direction(
    size_t from_index, size_t to_index, double angle) {
  path_builder.sgmt_linear_velocity_direction(from_index, to_index, angle);
}

void DifferentialTrajectoryGenerator::sgmt_linear_velocity_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_velocity_max_magnitude(from_index, to_index,
                                                  magnitude);
}

void DifferentialTrajectoryGenerator::sgmt_angular_velocity_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_angular_velocity_max_magnitude(from_index, to_index,
                                                   magnitude);
}

void DifferentialTrajectoryGenerator::sgmt_linear_acceleration_max_magnitude(
    size_t from_index, size_t to_index, double magnitude) {
  path_builder.sgmt_linear_acceleration_max_magnitude(from_index, to_index,
                                                      magnitude);
}

void DifferentialTrajectoryGenerator::sgmt_keep_in_circle(size_t from_index,
                                                          size_t to_index,
                                                          Translation2d center,
                                                          double radius) {
  path_builder.sgmt_keep_in_circle(from_index, to_index, {center.x, center.y},
                                   radius);
}

void DifferentialTrajectoryGenerator::sgmt_keep_in_polygon(
    size_t from_index, size_t to_index, rust::Vec<Translation2d> field_points) {
  std::vector<trajopt::Translation2d> cpp_field_points;
  for (const auto& field_point : field_points) {
    cpp_field_points.emplace_back(field_point.x, field_point.y);
  }
  path_builder.sgmt_keep_in_polygon(from_index, to_index, cpp_field_points);
}

void DifferentialTrajectoryGenerator::sgmt_keep_in_lane(
    size_t from_index, size_t to_index, Translation2d center_line_start,
    Translation2d center_line_end, double tolerance) {
  path_builder.sgmt_keep_in_lane(
      from_index, to_index, {center_line_start.x, center_line_start.y},
      {center_line_end.x, center_line_end.y}, tolerance);
}

void DifferentialTrajectoryGenerator::sgmt_keep_out_circle(size_t from_index,
                                                           size_t to_index,
                                                           Translation2d center,
                                                           double radius) {
  path_builder.sgmt_keep_out_circle(from_index, to_index, {center.x, center.y},
                                    radius);
}

void DifferentialTrajectoryGenerator::add_callback(
    rust::Fn<void(DifferentialTrajectory, int64_t)> callback) {
  path_builder.add_callback([=](const trajopt::DifferentialSolution& solution,
                                int64_t handle) {
    trajopt::DifferentialTrajectory cpp_trajectory{solution};

    rust::Vec<DifferentialTrajectorySample> rust_samples;
    for (const auto& cpp_sample : cpp_trajectory.samples) {
      rust_samples.push_back(DifferentialTrajectorySample{
          cpp_sample.timestamp, cpp_sample.x, cpp_sample.y, cpp_sample.heading,
          cpp_sample.velocity_l, cpp_sample.velocity_r,
          cpp_sample.angular_velocity, cpp_sample.acceleration_l,
          cpp_sample.acceleration_r, cpp_sample.force_l, cpp_sample.force_r});
    }

    callback(DifferentialTrajectory{rust_samples}, handle);
  });
}

DifferentialTrajectory DifferentialTrajectoryGenerator::generate(
    bool diagnostics, int64_t handle) const {
  trajopt::DifferentialTrajectoryGenerator generator{path_builder, handle};
  if (auto sol = generator.generate(diagnostics); sol.has_value()) {
    trajopt::DifferentialTrajectory cpp_trajectory{sol.value()};

    rust::Vec<DifferentialTrajectorySample> rust_samples;
    for (const auto& cpp_sample : cpp_trajectory.samples) {
      rust_samples.push_back(DifferentialTrajectorySample{
          cpp_sample.timestamp, cpp_sample.x, cpp_sample.y, cpp_sample.heading,
          cpp_sample.velocity_l, cpp_sample.velocity_r,
          cpp_sample.angular_velocity, cpp_sample.acceleration_l,
          cpp_sample.acceleration_r, cpp_sample.force_l, cpp_sample.force_r});
    }

    return DifferentialTrajectory{std::move(rust_samples)};
  } else {
    throw sol.error();
  }
}

std::unique_ptr<DifferentialTrajectoryGenerator>
differential_trajectory_generator_new() {
  return std::make_unique<DifferentialTrajectoryGenerator>();
}

void cancel_all() {
  trajopt::get_cancellation_flag() = 1;
}

}  // namespace trajopt::rsffi
