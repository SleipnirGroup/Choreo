import itertools
import json
import math
import os
from collections.abc import Sequence
from typing import Any, Literal, overload

import hal
from wpilib import get_deploy_directory, report_warning
from wpimath import (
    ChassisAccelerations,
    ChassisVelocities,
    DifferentialSample,
    HolonomicSample,
    Pose2d,
    Rotation2d,
)

from choreo.trajectory import (
    DifferentialTrajectory,
    EventMarker,
    SwerveTrajectory,
)
from choreo.trajectory import (
    SwerveSample as SwerveSample,
)
from choreo.util.traj_schema_version import TRAJ_SCHEMA_VERSION


def _number(value: object, field: str) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise TypeError(f"{field} must be a finite number")
    result = float(value)
    if not math.isfinite(result):
        raise ValueError(f"{field} must be a finite number")
    return result


def _sample_components(
    sample: dict[str, Any],
) -> tuple[float, Pose2d, ChassisVelocities, ChassisAccelerations]:
    pose = sample["pose"]
    translation = pose["translation"]
    rotation = pose["rotation"]
    velocity = sample["velocity"]
    acceleration = sample["acceleration"]
    return (
        _number(sample["time"], "time"),
        Pose2d(
            _number(translation["x"], "pose x"),
            _number(translation["y"], "pose y"),
            Rotation2d(_number(rotation["radians"], "pose rotation")),
        ),
        ChassisVelocities(
            _number(velocity["vx"], "velocity vx"),
            _number(velocity["vy"], "velocity vy"),
            _number(velocity["omega"], "velocity omega"),
        ),
        ChassisAccelerations(
            _number(acceleration["ax"], "acceleration ax"),
            _number(acceleration["ay"], "acceleration ay"),
            _number(acceleration["alpha"], "acceleration alpha"),
        ),
    )


@overload
def _load(
    trajectory_json_string: str, sample_type: Literal["Holonomic"]
) -> SwerveTrajectory: ...


@overload
def _load(
    trajectory_json_string: str, sample_type: Literal["Differential"]
) -> DifferentialTrajectory: ...


def _load(
    trajectory_json_string: str, sample_type: Literal["Holonomic", "Differential"]
) -> SwerveTrajectory | DifferentialTrajectory:
    data = json.loads(trajectory_json_string)
    name = data["name"]
    version = data["version"]
    if isinstance(version, bool) or version != TRAJ_SCHEMA_VERSION:
        raise ValueError(
            f"{name}.traj: Wrong version {version}. Expected {TRAJ_SCHEMA_VERSION}"
        )
    output = data["output"]
    if output is None:
        raise ValueError(f"{name}.traj: No generated trajectory output")
    if output["sampleType"] != sample_type:
        raise ValueError(
            f"{name}.traj: Expected {sample_type} samples, got {output['sampleType']}"
        )
    holonomic_samples: list[HolonomicSample] = []
    differential_samples: list[DifferentialSample] = []
    for raw in output["trajectory"]["samples"]:
        components = _sample_components(raw)
        if sample_type == "Differential":
            differential_samples.append(
                DifferentialSample(
                    *components,
                    _number(raw["leftVelocity"], "left velocity"),
                    _number(raw["rightVelocity"], "right velocity"),
                )
            )
        else:
            holonomic_samples.append(HolonomicSample(*components))
    samples: Sequence[HolonomicSample] = (
        differential_samples if sample_type == "Differential" else holonomic_samples
    )
    if (
        len(samples) < 2
        or samples[0].time != 0
        or any(a.time > b.time for a, b in itertools.pairwise(samples))
    ):
        raise ValueError(f"{name}.traj: Invalid sample timestamps")
    intervals = output["intervals"]
    if (
        not intervals
        or any(type(count) is not int or count < 1 for count in intervals)
        or sum(intervals) + 1 != len(samples)
    ):
        raise ValueError(f"{name}.traj: Invalid interval counts")
    waypoint_times = output["waypoints"]
    if len(waypoint_times) != len(intervals) + 1:
        raise ValueError(f"{name}.traj: Invalid waypoint timestamps")
    waypoint_indices = [0]
    for interval in intervals:
        waypoint_indices.append(waypoint_indices[-1] + interval)
    if any(
        _number(time, "waypoint time") != samples[index].time
        for time, index in zip(waypoint_times, waypoint_indices)
    ):
        raise ValueError(f"{name}.traj: Waypoint timestamps do not match samples")
    splits = output["splits"].copy()
    if not splits or splits[0] != 0:
        splits.insert(0, 0)
    if any(
        type(index) is not int or index not in waypoint_indices[:-1] for index in splits
    ) or any(a >= b for a, b in itertools.pairwise(splits)):
        raise ValueError(f"{name}.traj: Invalid split indices")

    events = []
    for event in data["events"]:
        event_name = event["name"]
        if (
            not isinstance(event_name, str)
            or not event_name
            or event_name.strip() != event_name
        ):
            raise ValueError(f"{name}.traj: Invalid event name")
        if not isinstance(event["enabled"], bool):
            raise TypeError(f"{name}.traj: Invalid event enabled flag")
        if not event["enabled"]:
            continue
        anchor = event["from"]["targetTime"]
        offset = event["from"]["offset"]["val"]
        if anchor is None or offset is None:
            report_warning(
                f"{name}.traj: Skipping unresolved event {event_name}", False
            )
            continue
        timestamp = _number(anchor, "event anchor") + _number(offset, "event offset")
        if samples[0].time <= timestamp <= samples[-1].time:
            events.append(EventMarker(timestamp, event_name))
    if sample_type == "Differential":
        return DifferentialTrajectory(name, differential_samples, splits, events)
    return SwerveTrajectory(name, holonomic_samples, splits, events)


def load_differential_trajectory_string(
    trajectory_json_string: str,
) -> DifferentialTrajectory:
    """Load v4 differential output from a JSON string."""
    hal.report_usage("ChoreoTrajectory", 2, "ChoreoLib")
    return _load(trajectory_json_string, "Differential")


def load_differential_trajectory(trajectory_name: str) -> DifferentialTrajectory:
    """Load a differential trajectory from the deploy directory."""
    with open(
        os.path.join(get_deploy_directory(), "choreo", trajectory_name + ".traj"),
        "r",
        encoding="utf-8",
    ) as trajectory_file:
        return load_differential_trajectory_string(trajectory_file.read())


def load_swerve_trajectory_string(trajectory_json_string: str) -> SwerveTrajectory:
    """Load v4 holonomic output from a JSON string."""
    hal.report_usage("ChoreoTrajectory", 1, "ChoreoLib")
    return _load(trajectory_json_string, "Holonomic")


def load_swerve_trajectory(trajectory_name: str) -> SwerveTrajectory:
    """Load a holonomic trajectory from the deploy directory."""
    with open(
        os.path.join(get_deploy_directory(), "choreo", trajectory_name + ".traj"),
        "r",
        encoding="utf-8",
    ) as trajectory_file:
        return load_swerve_trajectory_string(trajectory_file.read())
