// Copyright (c) TrajoptLib contributors

#pragma once

#include <array>
#include <optional>
#include <utility>

#include <Eigen/Geometry>

#include "trajopt/spline/cubic_hermite_spline.hpp"
#include "trajopt/spline/cubic_hermite_spline1d.hpp"
#include "trajopt/util/symbol_exports.hpp"

namespace trajopt {

/// Represents a cubic pose spline, which is a specific implementation of a
/// cubic hermite spline.
class TRAJOPT_DLLEXPORT CubicHermitePoseSplineHolonomic : CubicHermiteSpline {
 public:
  /// Pose2d with curvature.
  using PoseWithCurvature = std::pair<Eigen::Isometry2d, double>;

  /// Constructs a cubic pose spline.
  ///
  /// @param x_initial_control_vector The control vector for the initial point
  ///     in the x dimension.
  /// @param x_final_control_vector The control vector for the final point in
  ///     the x dimension.
  /// @param y_initial_control_vector The control vector for the initial point
  ///     in the y dimension.
  /// @param y_final_control_vector The control vector for the final point in
  ///     the y dimension.
  /// @param r0 Initial heading.
  /// @param r1 Final heading.
  CubicHermitePoseSplineHolonomic(
      std::array<double, 2> x_initial_control_vector,
      std::array<double, 2> x_final_control_vector,
      std::array<double, 2> y_initial_control_vector,
      std::array<double, 2> y_final_control_vector, Eigen::Rotation2Dd r0,
      Eigen::Rotation2Dd r1)
      : CubicHermiteSpline(x_initial_control_vector, x_final_control_vector,
                           y_initial_control_vector, y_final_control_vector),
        r0(r0),
        theta(0.0, (r0.inverse() * r1).smallestAngle(), 0, 0) {}

  /// Return course at point t.
  ///
  /// @param t The point t
  /// @return The course at point t.
  Eigen::Rotation2Dd GetCourse(double t) const {
    const PoseWithCurvature spline_point =
        CubicHermiteSpline::get_point(t).value();
    return Eigen::Rotation2Dd{spline_point.first.linear()};
  }

  /// Return heading at point t.
  ///
  /// @param t The point t
  /// @return The heading at point t.
  Eigen::Rotation2Dd get_heading(double t) const {
    return r0 * Eigen::Rotation2Dd{theta.get_position(t)};
  }

  /// Return heading rate at point t.
  ///
  /// @param t The point t
  /// @return The heading rate at point t.
  double get_heading_rate(double t) const { return theta.get_velocity(t); }

  /// Gets the pose and curvature at some point t on the spline.
  ///
  /// @param t The point t
  /// @param is_differential Whether the drivetrain is a differential drive.
  /// @return The pose and curvature at that point.
  std::optional<PoseWithCurvature> get_point(double t,
                                             bool is_differential) const {
    if (is_differential) {
      return CubicHermiteSpline::get_point(t);
    } else {
      const auto spline_point = CubicHermiteSpline::get_point(t).value();
      return PoseWithCurvature{
          Eigen::Translation2d{spline_point.first.translation()} *
              get_heading(t),
          spline_point.second};
    }
  }

 private:
  Eigen::Rotation2Dd r0;
  CubicHermiteSpline1d theta;
};

}  // namespace trajopt
