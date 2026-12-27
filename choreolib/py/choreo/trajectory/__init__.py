from __future__ import annotations

import math
from bisect import bisect_right
from dataclasses import dataclass
from typing import Generic, Self, TypeVar

import numpy as np
from wpimath import (
    ChassisAccelerations,
    ChassisVelocities,
    DifferentialSample,
    HolonomicSample,
    HolonomicTrajectory,
    Pose2d,
    Rotation2d,
    rkdp,
)

from choreo.util import DEFAULT_YEAR, get_flipper_for_year

SwerveSample = HolonomicSample
Sample = TypeVar("Sample", HolonomicSample, DifferentialSample)


@dataclass
class EventMarker:
    timestamp: float
    event: str

    def offset_by(self, timestamp_offset: float) -> EventMarker:
        return EventMarker(self.timestamp + timestamp_offset, self.event)


def _transformed_components(
    sample: HolonomicSample, mode: str
) -> tuple[Pose2d, ChassisVelocities, ChassisAccelerations]:
    pose = sample.pose
    velocity = sample.velocity
    acceleration = sample.acceleration
    if mode == "x":
        x_sign, y_sign, angle = -1, 1, math.pi - pose.rotation().radians()
    elif mode == "y":
        x_sign, y_sign, angle = 1, -1, -pose.rotation().radians()
    else:
        x_sign, y_sign, angle = -1, -1, math.pi + pose.rotation().radians()
    angular_sign = x_sign * y_sign
    return (
        Pose2d(x_sign * pose.x, y_sign * pose.y, Rotation2d(angle)),
        ChassisVelocities(
            x_sign * velocity.vx, y_sign * velocity.vy, angular_sign * velocity.omega
        ),
        ChassisAccelerations(
            x_sign * acceleration.ax,
            y_sign * acceleration.ay,
            angular_sign * acceleration.alpha,
        ),
    )


@dataclass
class _Trajectory(Generic[Sample]):
    name: str
    samples: list[Sample]
    splits: list[int]
    events: list[EventMarker]

    def _sample(self, timestamp: float) -> Sample:
        raise NotImplementedError

    def _transform(self, sample: Sample, mode: str) -> Sample:
        raise NotImplementedError

    def _offset(self, sample: Sample, offset: float) -> Sample:
        raise NotImplementedError

    def sample_at(
        self, timestamp: float, flip_for_red_alliance: bool = False
    ) -> Sample | None:
        if not self.samples:
            return None
        if timestamp <= self.samples[0].time:
            sample = self.samples[0]
        elif timestamp >= self.samples[-1].time:
            sample = self.samples[-1]
        else:
            sample = self._sample(timestamp)
        if flip_for_red_alliance:
            mode = "x" if get_flipper_for_year().IS_MIRRORED else "rotate"
            return self._transform(sample, mode)
        return sample

    def get_samples(self) -> list[Sample]:
        return self.samples

    def get_initial_pose(self, flip_for_red_alliance: bool = False) -> Pose2d | None:
        if not self.samples:
            return None
        sample = self.sample_at(self.samples[0].time, flip_for_red_alliance)
        return sample.pose if sample is not None else None

    def get_final_pose(self, flip_for_red_alliance: bool = False) -> Pose2d | None:
        if not self.samples:
            return None
        sample = self.sample_at(self.samples[-1].time, flip_for_red_alliance)
        return sample.pose if sample is not None else None

    def get_total_time(self) -> float:
        return self.samples[-1].time if self.samples else 0.0

    def get_poses(self) -> list[Pose2d]:
        return [sample.pose for sample in self.samples]

    def _transformed(self, mode: str) -> Self:
        return type(self)(
            self.name,
            [self._transform(sample, mode) for sample in self.samples],
            self.splits.copy(),
            self.events.copy(),
        )

    def flipped(self, year: int = DEFAULT_YEAR) -> Self:
        return self._transformed(
            "x" if get_flipper_for_year(year).IS_MIRRORED else "rotate"
        )

    def mirror_x(self) -> Self:
        return self._transformed("x")

    def mirror_y(self) -> Self:
        return self._transformed("y")

    def rotate_around(self) -> Self:
        return self._transformed("rotate")

    def get_split(self, index: int) -> Self | None:
        if index < 0 or index >= len(self.splits):
            return None
        start = self.splits[index]
        end = (
            self.splits[index + 1] + 1
            if index + 1 < len(self.splits)
            else len(self.samples)
        )
        samples = self.samples[start:end]
        if not samples:
            return type(self)(f"{self.name}[{index}]", [], [], [])
        start_time, end_time = samples[0].time, samples[-1].time
        return type(self)(
            f"{self.name}[{index}]",
            [self._offset(sample, -start_time) for sample in samples],
            [],
            [
                event.offset_by(-start_time)
                for event in self.events
                if start_time <= event.timestamp <= end_time
            ],
        )


class SwerveTrajectory(_Trajectory[HolonomicSample]):
    def _sample(self, timestamp: float) -> HolonomicSample:
        return HolonomicTrajectory(self.samples).sample_at(timestamp)

    def _transform(self, sample: HolonomicSample, mode: str) -> HolonomicSample:
        pose, velocity, acceleration = _transformed_components(sample, mode)
        return HolonomicSample(sample.time, pose, velocity, acceleration)

    def _offset(self, sample: HolonomicSample, offset: float) -> HolonomicSample:
        return HolonomicSample(
            sample.time + offset, sample.pose, sample.velocity, sample.acceleration
        )


class DifferentialTrajectory(_Trajectory[DifferentialSample]):
    def _sample(self, timestamp: float) -> DifferentialSample:
        # RobotPy's current WPILib differential interpolator aborts in Eigen.
        if math.isnan(timestamp):
            return self.samples[-1]
        index = bisect_right([sample.time for sample in self.samples], timestamp)
        start, end = self.samples[index - 1], self.samples[index]
        if start.time == timestamp:
            return start
        duration = end.time - start.time
        fraction = (timestamp - start.time) / duration
        initial = np.array(
            [
                [start.pose.x],
                [start.pose.y],
                [start.pose.rotation().radians()],
                [start.left_velocity],
                [start.right_velocity],
                [start.velocity.omega],
            ]
        )
        inputs = np.array(
            [
                [(end.left_velocity - start.left_velocity) / duration],
                [(end.right_velocity - start.right_velocity) / duration],
                [(end.velocity.omega - start.velocity.omega) / duration],
            ]
        )

        def dynamics(state, input):
            heading = state[2, 0]
            speed = (state[3, 0] + state[4, 0]) / 2
            return [
                speed * math.cos(heading),
                speed * math.sin(heading),
                state[5, 0],
                input[0, 0],
                input[1, 0],
                input[2, 0],
            ]

        state = rkdp(dynamics, initial, inputs, timestamp - start.time)
        heading = state[2, 0]
        speed = (state[3, 0] + state[4, 0]) / 2
        left, right = start.acceleration, end.acceleration
        return DifferentialSample(
            timestamp,
            Pose2d(state[0, 0], state[1, 0], Rotation2d(heading)),
            ChassisVelocities(
                speed * math.cos(heading), speed * math.sin(heading), state[5, 0]
            ),
            ChassisAccelerations(
                left.ax + (right.ax - left.ax) * fraction,
                left.ay + (right.ay - left.ay) * fraction,
                left.alpha + (right.alpha - left.alpha) * fraction,
            ),
            state[3, 0],
            state[4, 0],
        )

    def _transform(self, sample: DifferentialSample, mode: str) -> DifferentialSample:
        pose, velocity, acceleration = _transformed_components(sample, mode)
        left, right = sample.left_velocity, sample.right_velocity
        if mode != "rotate":
            left, right = right, left
        return DifferentialSample(
            sample.time, pose, velocity, acceleration, left, right
        )

    def _offset(self, sample: DifferentialSample, offset: float) -> DifferentialSample:
        return DifferentialSample(
            sample.time + offset,
            sample.pose,
            sample.velocity,
            sample.acceleration,
            sample.left_velocity,
            sample.right_velocity,
        )
