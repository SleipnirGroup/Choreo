# ChoreoLib

This is the robot-side library for loading and following Choreo paths. See the [Docs](https://choreo.autos/choreolib/installation/) for more details.

The Python package targets RobotPy `2027.1.0b1` and requires Python 3.12 or newer.

The loader accepts v4 trajectories and exposes WPILib `HolonomicSample` and
`DifferentialSample` objects. These samples do not contain force feedforwards.
Trajectory transforms use field-centered coordinates. Differential sampling
uses the equivalent Python integration while the current RobotPy differential
trajectory interpolator has an Eigen initialization defect.
