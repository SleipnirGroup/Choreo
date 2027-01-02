// Copyright (c) TrajoptLib contributors

#pragma once

#include <stdint.h>

#include <cassert>
#include <cstddef>
#include <functional>
#include <span>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Geometry>

#include "trajopt/constraint/angular_velocity_max_magnitude_constraint.hpp"
#include "trajopt/constraint/constraint.hpp"
#include "trajopt/constraint/keep_in_ellipse_constraint.hpp"
#include "trajopt/constraint/keep_in_lane_constraint.hpp"
#include "trajopt/constraint/keep_in_polygon_constraint.hpp"
#include "trajopt/constraint/keep_out_ellipse_constraint.hpp"
#include "trajopt/constraint/keep_out_polygon_constraint.hpp"
#include "trajopt/constraint/linear_acceleration_max_magnitude_constraint.hpp"
#include "trajopt/constraint/linear_velocity_direction_constraint.hpp"
#include "trajopt/constraint/linear_velocity_max_magnitude_constraint.hpp"
#include "trajopt/constraint/point_at_constraint.hpp"
#include "trajopt/constraint/pose_equality_constraint.hpp"
#include "trajopt/constraint/translation_equality_constraint.hpp"
#include "trajopt/path/path.hpp"
#include "trajopt/util/bumper.hpp"
#include "trajopt/util/generate_linear_initial_guess.hpp"
#include "trajopt/util/generate_spline_initial_guess.hpp"
#include "trajopt/util/initial_guess.hpp"
#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Path builder.
///
/// @tparam Drivetrain The drivetrain type (e.g., swerve, differential).
/// @tparam Solution The solution type (e.g., swerve, differential).
template <typename Drivetrain, typename Solution>
class TRAJOPT_DLLEXPORT PathBuilder {
 public:
  /// Constructs a path builder.
  ///
  /// @param bumper The robot's bumper, used when applying keep-in and keep-out
  ///     constraints.
  explicit PathBuilder(const Bumper& bumper) : bumper{bumper} {}

  /// Sets the Drivetrain object.
  ///
  /// @param drivetrain The drivetrain.
  void set_drivetrain(Drivetrain drivetrain) {
    path.drivetrain = std::move(drivetrain);
  }

  /// Sets the number of discrete samples for each trajectory segment.
  ///
  /// @param counts The sequence of control interval counts per segment. Length
  ///     is number of waypoints - 1.
  void set_control_interval_counts(std::vector<size_t>&& counts) {
    control_interval_counts = std::move(counts);
  }

  /// Gets the control interval counts.
  ///
  /// @return Control interval counts.
  const std::vector<size_t>& get_control_interval_counts() const {
    return control_interval_counts;
  }

  /// Adds a sequence of initial guess points between two waypoints.
  ///
  /// The points are inserted between the waypoints at fromIndex and
  /// fromIndex + 1. Linear interpolation between the waypoint initial guess
  /// points and these segment initial guess points is used as the initial guess
  /// of the robot's pose over the trajectory.
  ///
  /// @param from_index The index of the waypoint the initial guess point comes
  ///     after.
  /// @param guess_points The sequence of initial guess points.
  void sgmt_initial_guess_points(
      size_t from_index, std::span<const Eigen::Isometry2d> guess_points) {
    new_wpts(from_index + 1);
    std::vector<Eigen::Isometry2d>& to_initial_guess_points =
        initial_guess_points.at(from_index + 1);
    to_initial_guess_points.insert(to_initial_guess_points.begin(),
                                   guess_points.begin(), guess_points.end());
  }

  /// Applies a pose constraint to a waypoint, and adds an initial guess with
  /// the same pose.
  ///
  /// @param index The waypoint's index.
  /// @param pose The pose.
  void pose_wpt(size_t index, const Eigen::Isometry2d& pose) {
    wpt_constraint(index, PoseEqualityConstraint{pose});
    empty_wpt(index, pose);
  }

  /// Applies a pose constraint to a waypoint, and adds an initial guess with
  /// the same pose.
  ///
  /// @param index The waypoint's index.
  /// @param translation The translation.
  /// @param heading The heading in radians.
  void pose_wpt(size_t index, const Eigen::Vector2d& translation,
                double heading) {
    pose_wpt(index,
             Eigen::Translation2d{translation} * Eigen::Rotation2Dd{heading});
  }

  /// Applies a translation constraint to a waypoint, and adds an initial guess
  /// point with the same translation.
  ///
  /// @param index The waypoint's index.
  /// @param translation The translation.
  /// @param heading_guess The heading initial guess.
  void translation_wpt(size_t index, const Eigen::Vector2d& translation,
                       double heading_guess = 0.0) {
    wpt_constraint(index, TranslationEqualityConstraint{translation});
    empty_wpt(index, Eigen::Translation2d{translation} *
                         Eigen::Rotation2Dd{heading_guess});
  }

  /// Sets a waypoint's pose initial guess.
  ///
  /// @param index The waypoint's index.
  /// @param pose_guess The pose initial guess.
  void empty_wpt(size_t index, const Eigen::Isometry2d& pose_guess) {
    new_wpts(index);
    initial_guess_points.at(index).back() = pose_guess;
  }

  /// Sets a waypoint's pose initial guess.
  ///
  /// @param index The waypoint's index.
  /// @param translation_guess The translation initial guess.
  /// @param heading_guess The heading initial guess in radians.
  void empty_wpt(size_t index, const Eigen::Vector2d& translation_guess,
                 double heading_guess) {
    empty_wpt(index, Eigen::Translation2d{translation_guess} *
                         Eigen::Rotation2Dd{heading_guess});
  }

  /// Applies a linear velocity direction constraint to a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param angle The angle in radians.
  void wpt_linear_velocity_direction(size_t index, double angle) {
    wpt_constraint(index, LinearVelocityDirectionConstraint{angle});
  }

  /// Applies a linear velocity max magnitude constraint to a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre magnitude ≥ 0.
  void wpt_linear_velocity_max_magnitude(size_t index, double magnitude) {
    wpt_constraint(index, LinearVelocityMaxMagnitudeConstraint{magnitude});
  }

  /// Applies an angular velocity max magnitude constraint to a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre magnitude ≥ 0.
  void wpt_angular_velocity_max_magnitude(size_t index, double magnitude) {
    wpt_constraint(index, AngularVelocityMaxMagnitudeConstraint{magnitude});
  }

  /// Applies a linear acceleration max magnitude constraint to a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre magnitude ≥ 0.
  void wpt_linear_acceleration_max_magnitude(size_t index, double magnitude) {
    wpt_constraint(index, LinearAccelerationMaxMagnitudeConstraint{magnitude});
  }

  /// Applies a point-at constraint to a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param field_point The field point to point at.
  /// @param heading_tolerance The heading tolerance.
  /// @param flip Whether to point away from the field point.
  /// @pre heading_tolerance ≥ 0.
  void wpt_point_at(size_t index, const Eigen::Vector2d& field_point,
                    double heading_tolerance, bool flip) {
    wpt_constraint(index,
                   PointAtConstraint{field_point, heading_tolerance, flip});
  }

  /// Applies a keep-in ellipse constraint to a waypoint.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param index The waypoint's index.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre Both radii are positive.
  void wpt_keep_in_ellipse(size_t index, const Eigen::Isometry2d& center,
                           const Eigen::Vector2d& radii) {
    for (const auto& corner : bumper.corners()) {
      wpt_constraint(index, KeepInEllipseConstraint{corner, center, radii});
    }
  }

  /// Applies a keep-in polygon constraint to a waypoint.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param index The waypoint's index.
  /// @param field_points The points defining the keep-in polygon (must wind
  ///     counterclockwise).
  void wpt_keep_in_polygon(size_t index,
                           std::span<Eigen::Vector2d> field_points) {
    std::vector<Eigen::Vector2d> polygon{field_points.begin(),
                                         field_points.end()};
    for (const auto& corner : bumper.corners()) {
      wpt_constraint(index, KeepInPolygonConstraint{corner, polygon});
    }
  }

  /// Applies a keep-in lane constraint to a waypoint.
  ///
  /// Applies to the robot center.
  ///
  /// @param index The waypoint's index.
  /// @param center_line_start The center line's start point.
  /// @param center_line_end The center line's end point.
  /// @param tolerance The distance from the center line to each lane edge.
  void wpt_keep_in_lane(size_t index, const Eigen::Vector2d& center_line_start,
                        const Eigen::Vector2d& center_line_end,
                        double tolerance) {
    wpt_constraint(index, KeepInLaneConstraint{center_line_start,
                                               center_line_end, tolerance});
  }

  /// Applies a keep-out ellipse constraint to a waypoint.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param index The waypoint's index.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre Both radii are positive.
  void wpt_keep_out_ellipse(size_t index, const Eigen::Isometry2d& center,
                            const Eigen::Vector2d& radii) {
    wpt_constraint(index, KeepOutEllipseConstraint{bumper, center, radii});
  }

  /// Applies a keep-out polygon constraint to a waypoint.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param index The waypoint's index.
  /// @param field_points The polygon's vertices in any order. If the
  ///     polygon isn't convex, its convex hull is used.
  /// @pre field_points isn't empty.
  void wpt_keep_out_polygon(size_t index,
                            std::span<const Eigen::Vector2d> field_points) {
    std::vector<Eigen::Vector2d> polygon{field_points.begin(),
                                         field_points.end()};
    wpt_constraint(index, KeepOutPolygonConstraint{bumper, polygon});
  }

  /// Applies a linear velocity direction constraint between two waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param angle The angle in radians.
  /// @pre from_index < to_index.
  void sgmt_linear_velocity_direction(size_t from_index, size_t to_index,
                                      double angle) {
    sgmt_constraint(from_index, to_index,
                    LinearVelocityDirectionConstraint{angle});
  }

  /// Applies a linear velocity max magnitude constraint between two waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre from_index < to_index.
  /// @pre magnitude ≥ 0.
  void sgmt_linear_velocity_max_magnitude(size_t from_index, size_t to_index,
                                          double magnitude) {
    sgmt_constraint(from_index, to_index,
                    LinearVelocityMaxMagnitudeConstraint{magnitude});
  }

  /// Applies an angular velocity max magnitude constraint between two
  /// waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre from_index < to_index.
  /// @pre magnitude ≥ 0.
  void sgmt_angular_velocity_max_magnitude(size_t from_index, size_t to_index,
                                           double magnitude) {
    sgmt_constraint(from_index, to_index,
                    AngularVelocityMaxMagnitudeConstraint{magnitude});
  }

  /// Applies a linear acceleration max magnitude constraint between two
  /// waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param magnitude The magnitude.
  /// @pre from_index < to_index.
  /// @pre magnitude ≥ 0.
  void sgmt_linear_acceleration_max_magnitude(size_t from_index,
                                              size_t to_index,
                                              double magnitude) {
    sgmt_constraint(from_index, to_index,
                    LinearAccelerationMaxMagnitudeConstraint{magnitude});
  }

  /// Applies a point-at constraint between two waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param field_point The field point to point at.
  /// @param heading_tolerance The heading tolerance.
  /// @param flip Whether to point away from the field point.
  /// @pre from_index < to_index.
  /// @pre heading_tolerance ≥ 0.
  void sgmt_point_at(size_t from_index, size_t to_index,
                     const Eigen::Vector2d& field_point,
                     double heading_tolerance, bool flip) {
    sgmt_constraint(from_index, to_index,
                    PointAtConstraint{field_point, heading_tolerance, flip});
  }

  /// Applies a keep-in ellipse constraint between two waypoints.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre from_index < to_index.
  /// @pre Both radii are positive.
  void sgmt_keep_in_ellipse(size_t from_index, size_t to_index,
                            const Eigen::Isometry2d& center,
                            const Eigen::Vector2d& radii) {
    for (const auto& corner : bumper.corners()) {
      sgmt_constraint(from_index, to_index,
                      KeepInEllipseConstraint{corner, center, radii});
    }
  }

  /// Applies a keep-in polygon constraint between two waypoints.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param field_points The points defining the keep-in polygon (must wind
  ///     counterclockwise).
  /// @pre from_index < to_index.
  void sgmt_keep_in_polygon(size_t from_index, size_t to_index,
                            std::span<Eigen::Vector2d> field_points) {
    std::vector<Eigen::Vector2d> polygon{field_points.begin(),
                                         field_points.end()};
    for (const auto& corner : bumper.corners()) {
      sgmt_constraint(from_index, to_index,
                      KeepInPolygonConstraint{corner, polygon});
    }
  }

  /// Applies a keep-in lane constraint between two waypoints.
  ///
  /// Applies to the robot center.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param center_line_start The center line's start point.
  /// @param center_line_end The center line's end point.
  /// @param tolerance The distance from the center line to each lane edge.
  /// @pre from_index < to_index.
  void sgmt_keep_in_lane(size_t from_index, size_t to_index,
                         const Eigen::Vector2d& center_line_start,
                         const Eigen::Vector2d& center_line_end,
                         double tolerance) {
    sgmt_constraint(
        from_index, to_index,
        KeepInLaneConstraint{center_line_start, center_line_end, tolerance});
  }

  /// Applies a keep-out ellipse constraint between two waypoints.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param center The ellipse's center pose. Its semi-axes are along the
  ///     pose's x and y axes.
  /// @param radii The ellipse's semi-axis lengths along those axes.
  /// @pre from_index < to_index.
  /// @pre Both radii are positive.
  void sgmt_keep_out_ellipse(size_t from_index, size_t to_index,
                             const Eigen::Isometry2d& center,
                             const Eigen::Vector2d& radii) {
    sgmt_constraint(from_index, to_index,
                    KeepOutEllipseConstraint{bumper, center, radii});
  }

  /// Applies a keep-out polygon constraint between two waypoints.
  ///
  /// Applies to the robot bumper.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param field_points The polygon's vertices in any order. If the
  ///     polygon isn't convex, its convex hull is used.
  /// @pre from_index < to_index.
  /// @pre field_points isn't empty.
  void sgmt_keep_out_polygon(size_t from_index, size_t to_index,
                             std::span<const Eigen::Vector2d> field_points) {
    std::vector<Eigen::Vector2d> polygon{field_points.begin(),
                                         field_points.end()};
    sgmt_constraint(from_index, to_index,
                    KeepOutPolygonConstraint{bumper, polygon});
  }

  /// Adds a callback to retrieve the state of the solver as a Solution.
  ///
  /// This callback will run on every iteration of the solver.
  ///
  /// @param callback A callback whose first parameter is the Solution based on
  ///     the solver's state at that iteration, and second parameter is the
  ///     handle passed into Generate().
  void add_callback(
      const std::function<void(const Solution& solution, int64_t handle)>
          callback) {
    path.callbacks.push_back(callback);
  }

  /// Gets the DifferentialPath being constructed.
  ///
  /// @return The path.
  Path<Drivetrain, Solution>& get_path() { return path; }

  /// Calculates a discrete, linear initial guess of the x, y, and heading of
  /// the robot that goes through each segment.
  ///
  /// @return The initial guess.
  InitialGuess calculate_linear_initial_guess() const {
    return generate_linear_initial_guess(initial_guess_points,
                                         control_interval_counts);
  }

  /// Calculates a discrete, spline initial guess of the x, y, and heading of
  /// the robot that goes through each segment.
  ///
  /// @return The initial guess.
  InitialGuess calculate_spline_initial_guess() const {
    return generate_spline_initial_guess<Solution>(initial_guess_points,
                                                   control_interval_counts);
  }

 private:
  /// The path.
  Path<Drivetrain, Solution> path;

  /// The robot's bumper.
  Bumper bumper;

  /// The initial guess points.
  std::vector<std::vector<Eigen::Isometry2d>> initial_guess_points;

  /// The control interval counts.
  std::vector<size_t> control_interval_counts;

  /// Applies a constraint at a waypoint.
  ///
  /// @param index The waypoint's index.
  /// @param constraint The constraint.
  void wpt_constraint(size_t index, const Constraint& constraint) {
    new_wpts(index);
    path.waypoints.at(index).waypoint_constraints.push_back(constraint);
  }

  /// Applies a constraint to the continuum of states between two waypoints.
  ///
  /// @param from_index The first waypoint's index.
  /// @param to_index The second waypoint's index.
  /// @param constraint The constraint.
  /// @pre from_index < to_index.
  void sgmt_constraint(size_t from_index, size_t to_index,
                       const Constraint& constraint) {
    assert(from_index < to_index);

    new_wpts(to_index);
    path.waypoints.at(from_index).waypoint_constraints.push_back(constraint);
    for (size_t index = from_index + 1; index <= to_index; ++index) {
      path.waypoints.at(index).waypoint_constraints.push_back(constraint);
      path.waypoints.at(index).segment_constraints.push_back(constraint);
    }
  }

  /// Adds new waypoints up to and including the given index.
  ///
  /// @param final_index The final index.
  void new_wpts(size_t final_index) {
    if (final_index < path.waypoints.size()) {
      return;
    }

    for (size_t i = path.waypoints.size(); i <= final_index; ++i) {
      path.waypoints.emplace_back();
      initial_guess_points.emplace_back(
          std::vector{Eigen::Isometry2d::Identity()});
      if (i != 0) {
        control_interval_counts.push_back(40);
      }
    }
  }
};

}  // namespace trajopt
