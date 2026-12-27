from math import pi

import pytest
from choreo.trajectory import DifferentialTrajectory, SwerveTrajectory
from choreo.util import MirroredFlipper, MirroredYFlipper, RotateAroundFlipper
from choreo.util.field_dimensions import FIELD_LENGTH, FIELD_WIDTH
from wpimath import (
    ChassisAccelerations,
    ChassisVelocities,
    DifferentialSample,
    HolonomicSample,
    Pose2d,
    Rotation2d,
)


def test_centered_field_transforms():
    x, y = FIELD_LENGTH / 2, FIELD_WIDTH / 2
    assert (MirroredFlipper.flip_x(x), MirroredFlipper.flip_y(y)) == (-x, y)
    assert (MirroredYFlipper.flip_x(x), MirroredYFlipper.flip_y(y)) == (x, -y)
    assert (RotateAroundFlipper.flip_x(x), RotateAroundFlipper.flip_y(y)) == (-x, -y)
    assert (RotateAroundFlipper.flip_x(0), RotateAroundFlipper.flip_y(0)) == (0, 0)
    assert MirroredFlipper.flip_heading(0.7) == pi - 0.7
    assert MirroredYFlipper.flip_heading(0.7) == -0.7
    assert RotateAroundFlipper.flip_heading(0.7) == pi + 0.7


@pytest.mark.parametrize("differential", [False, True])
def test_wpilib_sample_transforms(differential):
    components = (
        1.0,
        Pose2d(1, 2, Rotation2d(0.7)),
        ChassisVelocities(3, 4, 5),
        ChassisAccelerations(6, 7, 8),
    )
    if differential:
        source = DifferentialSample(*components, 9, 10)
        trajectory = DifferentialTrajectory("Path", [source], [0], [])
    else:
        source = HolonomicSample(*components)
        trajectory = SwerveTrajectory("Path", [source], [0], [])
    mirrored = trajectory.mirror_x().samples[0]
    rotated = trajectory.rotate_around().samples[0]
    assert mirrored.pose.x == pytest.approx(-1)
    assert mirrored.pose.y == pytest.approx(2)
    assert mirrored.pose.rotation().radians() == pytest.approx(pi - 0.7)
    assert mirrored.velocity.vx == pytest.approx(-3)
    assert mirrored.velocity.vy == pytest.approx(4)
    assert mirrored.velocity.omega == pytest.approx(-5)
    assert mirrored.acceleration.alpha == pytest.approx(-8)
    assert rotated.pose.x == pytest.approx(-1)
    assert rotated.pose.y == pytest.approx(-2)
    assert rotated.velocity.vx == pytest.approx(-3)
    assert rotated.velocity.vy == pytest.approx(-4)
    assert rotated.velocity.omega == pytest.approx(5)
    if differential:
        assert (mirrored.left_velocity, mirrored.right_velocity) == (10, 9)
        assert (rotated.left_velocity, rotated.right_velocity) == (9, 10)
