// Copyright (c) Choreo contributors

#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <vector>

#include <Eigen/Geometry>
#include <sleipnir/optimization/problem.hpp>
#include <sleipnir/optimization/solver/exit_status.hpp>
#include <trajopt/constraint/heading_angle_constraint.hpp>
#include <trajopt/constraint/point_at_constraint.hpp>
#include <trajopt/differential_trajectory_generator.hpp>
#include <trajopt/util/generate_linear_initial_guess.hpp>
#include <trajopt/util/generate_spline_initial_guess.hpp>

void check_initial_guess_headings() {
  const std::vector<std::vector<Eigen::Isometry2d>> points{
      {Eigen::Translation2d{1.0, 0.0} * Eigen::Rotation2Dd{3.0}},
      {Eigen::Translation2d{0.0, 0.0} * Eigen::Rotation2Dd{-3.0}},
      {Eigen::Translation2d{-1.0, -0.1} * Eigen::Rotation2Dd{-2.9}}};
  const std::vector<size_t> intervals{4, 4};
  const auto linear =
      trajopt::generate_linear_initial_guess<trajopt::DifferentialSolution>(
          points, intervals);
  const auto spline =
      trajopt::generate_spline_initial_guess<trajopt::DifferentialSolution>(
          points, intervals);
  for (const auto* solution : {&linear, &spline}) {
    if (solution->heading.size() != 9 ||
        solution->heading.back() <= std::numbers::pi) {
      throw std::runtime_error(
          "initial guess did not cross the heading branch cut");
    }
    for (size_t i = 1; i < solution->heading.size(); ++i) {
      if (std::abs(solution->heading[i] - solution->heading[i - 1]) >
          std::numbers::pi) {
        throw std::runtime_error("initial guess headings are discontinuous");
      }
    }
  }
}

void check_heading(double target, double initial, bool require_success = true) {
  slp::Problem<double> problem;
  auto heading = problem.real_decision_variable();
  heading.set_value(initial);
  problem.minimize((heading - initial) * (heading - initial));
  slp::Real<double> zero{0.0};
  slp::Pose2<double> pose{slp::RealVector<double>{{zero}, {zero}},
                          slp::Rotation2{heading}};
  slp::RealVector<double> zero_translation{{zero}, {zero}};
  trajopt::HeadingAngleConstraint{target, 0.0}.apply(
      problem, pose, zero_translation, zero, zero_translation, zero);
  const auto status = problem.solve();
  if ((require_success && status != slp::ExitStatus::SUCCESS) ||
      (status == slp::ExitStatus::SUCCESS &&
       std::abs(std::remainder(heading.value() - target,
                               2.0 * std::numbers::pi)) > 1e-3)) {
    throw std::runtime_error(
        "exact heading constraint was not enforced: target " +
        std::to_string(target) + ", initial " + std::to_string(initial) +
        ", result " + std::to_string(heading.value()));
  }
}

void check_constraint(trajopt::PointAtConstraint constraint, double initial,
                      double expected) {
  slp::Problem<double> problem;
  auto heading = problem.real_decision_variable();
  heading.set_value(initial);
  problem.minimize(heading * heading);

  slp::Real<double> zero{0.0};
  slp::Pose2<double> pose{slp::RealVector<double>{{zero}, {zero}},
                          slp::Rotation2{heading}};
  slp::RealVector<double> zero_translation{{zero}, {zero}};
  constraint.apply(problem, pose, zero_translation, zero, zero_translation,
                   zero);

  if (problem.solve() != slp::ExitStatus::SUCCESS ||
      std::abs(heading.value() - expected) > 1e-3) {
    throw std::runtime_error("robot-local point-at direction was not enforced");
  }
}

int main() {
  try {
    check_initial_guess_headings();
    check_heading(0.0, 0.2);
    check_heading(0.0, std::numbers::pi, false);
    check_heading(std::numbers::pi, -3.0);
    check_heading(-std::numbers::pi / 2.0, 1.4, false);
    check_constraint(trajopt::PointAtConstraint::with_heading(
                         {1.0, 0.0}, 0.1, std::numbers::pi / 2.0),
                     -1.5, -std::numbers::pi / 2.0 + 0.1);
    check_constraint(trajopt::PointAtConstraint{{1.0, 0.0}, 0.1, true}, 3.0,
                     std::numbers::pi - 0.1);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
