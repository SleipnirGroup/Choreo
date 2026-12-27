// Copyright (c) TrajoptLib contributors

#include "trajopt/differential_trajectory_generator.hpp"

#include <stdint.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <expected>
#include <numeric>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Geometry>
#include <sleipnir/autodiff/matrix.hpp>
#include <sleipnir/autodiff/pose2.hpp>
#include <sleipnir/autodiff/real.hpp>
#include <sleipnir/autodiff/rotation2.hpp>
#include <sleipnir/optimization/solver/control_flow.hpp>
#include <sleipnir/optimization/solver/exit_status.hpp>
#include <sleipnir/optimization/solver/iteration_info.hpp>

#include "trajopt/util/cancellation.hpp"
#include "trajopt/util/trajopt_util.hpp"

// Physics notation in this file:
//
//   x = linear position
//   v = linear velocity
//   a = linear acceleration
//   θ = heading
//   ω = angular velocity
//   α = angular acceleration
//   F = force
//   τ = torque
//   t = time
//
// A `d` prefix to one of these means delta.

namespace trajopt {

/// Returns the field-frame linear velocity and acceleration of a differential
/// drive.
inline std::pair<slp::RealVector<double>, slp::RealVector<double>>
chassis_to_field_motion(const slp::Rotation2<double>& θ,
                        const slp::Real<double>& vl,
                        const slp::Real<double>& vr,
                        const slp::Real<double>& al,
                        const slp::Real<double>& ar,
                        const slp::Real<double>& ω) {
  auto v = (vl + vr) / 2;
  slp::RealVector<double> v_chassis{{v}, {0.0}};
  slp::RealVector<double> a_chassis{{(al + ar) / 2}, {ω * v}};
  return {θ * v_chassis, θ * a_chassis};
}

DifferentialTrajectoryGenerator::DifferentialTrajectoryGenerator(
    DifferentialPathBuilder path_builder, int64_t handle)
    : path(path_builder.get_path()),
      Ns(path_builder.get_control_interval_counts()) {
  // See equations just before (12.35) and (12.36) in
  // https://controls-in-frc.link/ for wheel acceleration equations.
  //
  //   dx/dt = v cosθ
  //   dy/dt = v sinθ
  //   dθ/dt = ω
  //   dvₗ/dt = (1/m + r_b²/J) Fₗ + (1/m - r_b²/J) Fᵣ
  //   dvᵣ/dt = (1/m - r_b²/J) Fₗ + (1/m + r_b²/J) Fᵣ
  //
  // where
  //
  //   v = (vₗ + vᵣ) / 2
  //   ω = (vᵣ - vₗ) / (2r_b)

  const auto& m = path.drivetrain.mass;
  double r_b = path.drivetrain.trackwidth / 2;
  const auto& J = path.drivetrain.moi;

  Eigen::Matrix<double, 2, 2> B{
      {1.0 / m + r_b * r_b / J, 1.0 / m - r_b * r_b / J},
      {1.0 / m - r_b * r_b / J, 1.0 / m + r_b * r_b / J}};

  auto f = [this, &B](
               const slp::RealMatrix<double>& x,
               const slp::RealMatrix<double>& u) -> slp::RealMatrix<double> {
    slp::RealVector<double> xdot{5};

    auto v = (x[3] + x[4]) / 2.0;
    xdot[0] = v * cos(x[2]);
    xdot[1] = v * sin(x[2]);
    xdot[2] = (x[4] - x[3]) / path.drivetrain.trackwidth;
    xdot[slp::last(2)] = B * u;

    return xdot;
  };

  auto initial_guess = path_builder.calculate_spline_initial_guess();

  problem.add_callback(
      [this,
       handle = handle](const slp::IterationInfo<double>&) -> slp::ControlFlow {
        constexpr int fps = 60;
        constexpr std::chrono::duration<double> time_per_frame{1.0 / fps};

        // FPS limit on sending updates
        static auto last_frame_time = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        if (now - last_frame_time < time_per_frame) {
          return trajopt::get_cancellation_flag();
        }

        last_frame_time = now;

        auto soln = construct_differential_solution();
        for (auto& callback : this->path.callbacks) {
          callback(soln, handle);
        }

        return trajopt::get_cancellation_flag();
      });

  size_t wpt_cnt = path.waypoints.size();
  size_t sgmt_cnt = path.waypoints.size() - 1;
  size_t samp_tot = get_index(Ns, wpt_cnt - 1, 0) + 1;

  x.reserve(samp_tot);
  y.reserve(samp_tot);
  θ.reserve(samp_tot);
  vl.reserve(samp_tot);
  vr.reserve(samp_tot);
  al.reserve(samp_tot);
  ar.reserve(samp_tot);

  Fl.reserve(samp_tot);
  Fr.reserve(samp_tot);

  dts.reserve(samp_tot);

  for (size_t index = 0; index < samp_tot; ++index) {
    x.emplace_back(problem.real_decision_variable());
    y.emplace_back(problem.real_decision_variable());
    θ.emplace_back(problem.real_decision_variable());
    vl.emplace_back(problem.real_decision_variable());
    vr.emplace_back(problem.real_decision_variable());
    al.emplace_back(problem.real_decision_variable());
    ar.emplace_back(problem.real_decision_variable());

    Fl.emplace_back(problem.real_decision_variable());
    Fr.emplace_back(problem.real_decision_variable());

    auto& dt = dts.emplace_back(problem.real_decision_variable());
    problem.subject_to(slp::bounds(0, dt, 3));
  }

  constexpr int num_wheels = 2;

  // Minimize total time
  const double chassis_max_force = path.drivetrain.wheel_max_torque *
                                   num_wheels / path.drivetrain.wheel_radius;
  const double chassis_max_a = chassis_max_force / path.drivetrain.mass;
  const double chassis_max_v =
      path.drivetrain.wheel_radius * path.drivetrain.wheel_max_angular_velocity;
  const double chassis_max_ω = chassis_max_v / (path.drivetrain.trackwidth / 2);
  const double chassis_max_α = chassis_max_a / (path.drivetrain.trackwidth / 2);
  for (size_t sgmt_index = 0; sgmt_index < Ns.size(); ++sgmt_index) {
    size_t N_sgmt = Ns.at(sgmt_index);
    size_t sgmt_start = get_index(Ns, sgmt_index);
    size_t sgmt_end = get_index(Ns, sgmt_index + 1);

    if (N_sgmt != 0) {
      // Use initialGuess and Ns to find the dx, dy, dθ between wpts
      const double dx =
          initial_guess.x.at(sgmt_end) - initial_guess.x.at(sgmt_start);
      const double dy =
          initial_guess.y.at(sgmt_end) - initial_guess.y.at(sgmt_start);
      const double dist = std::hypot(dx, dy);
      const double θ_0 = initial_guess.heading.at(sgmt_start);
      const double θ_1 = initial_guess.heading.at(sgmt_end);
      const double dθ = std::abs(angle_modulus(θ_1 - θ_0));

      const double angular_time =
          calculate_trapezoidal_time(dθ, chassis_max_ω, chassis_max_α);
      const double linear_time = calculate_trapezoidal_time(
          dist, std::min(chassis_max_v, dist / angular_time), chassis_max_a);
      const double sgmt_time = angular_time + linear_time;

      for (size_t index = sgmt_start; index < sgmt_end; ++index) {
        dts.at(index).set_value(sgmt_time / N_sgmt);
      }
    }
  }
  problem.minimize(std::accumulate(dts.begin(), dts.end(), slp::Real{0.0}));

  // Apply dynamics constraints
  for (size_t wpt_index = 0; wpt_index < wpt_cnt - 1; ++wpt_index) {
    size_t N_sgmt = Ns.at(wpt_index);

    for (size_t sample_index = 0; sample_index < N_sgmt; ++sample_index) {
      size_t index = get_index(Ns, wpt_index, sample_index);

      slp::RealMatrix<double> x_k{{x.at(index)},
                                  {y.at(index)},
                                  {θ.at(index)},
                                  {vl.at(index)},
                                  {vr.at(index)}};
      slp::RealMatrix<double> u_k{{Fl.at(index)}, {Fr.at(index)}};

      slp::RealMatrix<double> x_k_1{{x.at(index + 1)},
                                    {y.at(index + 1)},
                                    {θ.at(index + 1)},
                                    {vl.at(index + 1)},
                                    {vr.at(index + 1)}};
      slp::RealMatrix<double> u_k_1{{Fl.at(index + 1)}, {Fr.at(index + 1)}};

      auto dt_k = dts.at(index);
      if (sample_index < N_sgmt - 1) {
        auto dt_k_1 = dts.at(index + 1);
        problem.subject_to(dt_k_1 == dt_k);
      }

      // Dynamics constraints - direct collocation
      // (https://mec560sbu.github.io/2016/09/30/direct_collocation/)
      auto xdot_k = f(x_k, u_k);
      auto xdot_k_1 = f(x_k_1, u_k_1);
      auto xdot_c =
          -3 / (2 * dt_k) * (x_k - x_k_1) - 0.25 * (xdot_k + xdot_k_1);

      auto x_c = 0.5 * (x_k + x_k_1) + dt_k / 8 * (xdot_k - xdot_k_1);
      auto u_c = 0.5 * (u_k + u_k_1);

      problem.subject_to(xdot_c == f(x_c, u_c));
    }
  }

  // Apply wheel power constraints
  for (size_t index = 0; index < samp_tot; ++index) {
    const double v_max = path.drivetrain.wheel_radius *
                         path.drivetrain.wheel_max_angular_velocity;

    // −vₘₐₓ < vₗ < vₘₐₓ
    // −vₘₐₓ < vᵣ < vₘₐₓ
    problem.subject_to(slp::bounds(-v_max, vl.at(index), v_max));
    problem.subject_to(slp::bounds(-v_max, vr.at(index), v_max));

    // τ = r x F
    // F = τ/r
    const double wheel_max_force =
        path.drivetrain.wheel_max_torque / path.drivetrain.wheel_radius;

    // friction = μmg
    const double normal_force_per_wheel =
        path.drivetrain.mass * 9.8 / num_wheels;
    const double wheel_max_friction_force =
        path.drivetrain.wheel_cof * normal_force_per_wheel;

    const double F_max = std::min(wheel_max_force, wheel_max_friction_force);

    // −Fₘₐₓ < Fₗ < Fₘₐₓ
    problem.subject_to(slp::bounds(-F_max, Fl.at(index), F_max));

    // −Fₘₐₓ < Fᵣ < Fₘₐₓ
    problem.subject_to(slp::bounds(-F_max, Fr.at(index), F_max));

    // Apply wheel acceleration constraints
    //
    //   aₖ = Buₖ
    slp::RealMatrix<double> a_k{{al.at(index)}, {ar.at(index)}};
    slp::RealMatrix<double> u_k{{Fl.at(index)}, {Fr.at(index)}};
    problem.subject_to(a_k == B * u_k);
  }

  for (size_t wpt_index = 0; wpt_index < wpt_cnt; ++wpt_index) {
    // First index of next wpt - 1
    size_t index = get_index(Ns, wpt_index, 0);

    slp::Pose2<double> pose_k{
        slp::RealVector<double>{{x.at(index)}, {y.at(index)}},
        slp::Rotation2{θ.at(index)}};
    auto ω_k = (vr.at(index) - vl.at(index)) / path.drivetrain.trackwidth;
    auto [v_k, a_k] =
        chassis_to_field_motion(pose_k.rotation(), vl.at(index), vr.at(index),
                                al.at(index), ar.at(index), ω_k);
    auto α_k = (ar.at(index) - al.at(index)) / path.drivetrain.trackwidth;

    for (auto& constraint : path.waypoints.at(wpt_index).waypoint_constraints) {
      std::visit(
          [&](auto&& arg) { arg.apply(problem, pose_k, v_k, ω_k, a_k, α_k); },
          constraint);
    }
  }

  for (size_t sgmt_index = 0; sgmt_index < sgmt_cnt; ++sgmt_index) {
    size_t start_index = get_index(Ns, sgmt_index, 0);
    size_t end_index = get_index(Ns, sgmt_index + 1, 0);

    for (size_t index = start_index; index < end_index; ++index) {
      slp::Pose2<double> pose_k{
          slp::RealVector<double>{{x.at(index)}, {y.at(index)}},
          slp::Rotation2{θ.at(index)}};
      auto ω_k = (vr.at(index) - vl.at(index)) / path.drivetrain.trackwidth;
      auto [v_k, a_k] =
          chassis_to_field_motion(pose_k.rotation(), vl.at(index), vr.at(index),
                                  al.at(index), ar.at(index), ω_k);
      auto α_k = (ar.at(index) - al.at(index)) / path.drivetrain.trackwidth;

      for (auto& constraint :
           path.waypoints.at(sgmt_index + 1).segment_constraints) {
        std::visit(
            [&](auto&& arg) { arg.apply(problem, pose_k, v_k, ω_k, a_k, α_k); },
            constraint);
      }
    }
  }

  apply_initial_guess(initial_guess);
}

std::expected<DifferentialSolution, slp::ExitStatus>
DifferentialTrajectoryGenerator::generate(bool diagnostics) {
  get_cancellation_flag() = slp::ControlFlow::CONTINUE;

  // tolerance of 1e-4 is 0.1 mm
  auto status = problem.solve({.tolerance = 1e-4, .diagnostics = diagnostics});

  if (static_cast<int>(status) < 0 ||
      status == slp::ExitStatus::CALLBACK_REQUESTED_STOP) {
    return std::unexpected{status};
  } else {
    return construct_differential_solution();
  }
}

void DifferentialTrajectoryGenerator::apply_initial_guess(
    const DifferentialSolution& solution) {
  size_t sample_total = x.size();
  for (size_t sample_index = 0; sample_index < sample_total; ++sample_index) {
    x[sample_index].set_value(solution.x[sample_index]);
    y[sample_index].set_value(solution.y[sample_index]);
    θ[sample_index].set_value(solution.heading[sample_index]);
  }

  vl[0].set_value(0.0);
  vr[0].set_value(0.0);
  al[0].set_value(0.0);
  ar[0].set_value(0.0);

  for (size_t sample_index = 1; sample_index < sample_total; ++sample_index) {
    double linear_velocity =
        std::hypot(solution.x[sample_index] - solution.x[sample_index - 1],
                   solution.y[sample_index] - solution.y[sample_index - 1]) /
        solution.dt[sample_index];
    double heading = solution.heading[sample_index];
    double last_heading = solution.heading[sample_index - 1];

    double ω = Eigen::Rotation2Dd{heading - last_heading}.smallestAngle() /
               solution.dt[sample_index];
    vl[sample_index].set_value(
        (linear_velocity - path.drivetrain.trackwidth / 2 * ω));
    vr[sample_index].set_value(
        (linear_velocity + path.drivetrain.trackwidth / 2 * ω));
    al[sample_index].set_value(
        (vl[sample_index].value() - vl[sample_index - 1].value()) /
        solution.dt[sample_index]);
    ar[sample_index].set_value(
        (vr[sample_index].value() - vr[sample_index - 1].value()) /
        solution.dt[sample_index]);
  }
}

DifferentialSolution
DifferentialTrajectoryGenerator::construct_differential_solution() {
  auto get_value = [](auto& var) { return var.value(); };

  auto vector_value = [&](std::vector<slp::Real<double>>& row) {
    return row | std::views::transform(get_value) |
           std::ranges::to<std::vector>();
  };
  const auto& trackwidth = path.drivetrain.trackwidth;
  std::vector<double> ω;
  for (size_t sample = 0; sample < vl.size(); ++sample) {
    ω.push_back((vr.at(sample).value() - vl.at(sample).value()) / trackwidth);
  }
  std::vector<double> α;
  for (size_t sample = 0; sample < al.size(); ++sample) {
    α.push_back((ar.at(sample).value() - al.at(sample).value()) / trackwidth);
  }
  return DifferentialSolution{
      vector_value(dts),
      vector_value(x),
      vector_value(y),
      vector_value(θ),
      vector_value(vl),
      vector_value(vr),
      ω,
      vector_value(al),
      vector_value(ar),
      α,
      vector_value(Fl),
      vector_value(Fr),
  };
}

}  // namespace trajopt
