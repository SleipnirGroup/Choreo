import json
import math
import os
import subprocess

import choreo
import pytest
from choreo.trajectory import DifferentialTrajectory
from wpimath import (
    ChassisAccelerations,
    ChassisVelocities,
    DifferentialSample,
    HolonomicSample,
    Pose2d,
    Rotation2d,
)


def sample(time, differential=False):
    result = {
        "time": time,
        "pose": {
            "translation": {"x": time, "y": 0.0},
            "rotation": {"radians": 0.0},
        },
        "velocity": {"vx": 1.0, "vy": 0.0, "omega": 0.0},
        "acceleration": {"ax": 0.0, "ay": 0.0, "alpha": 0.0},
    }
    if differential:
        result.update(leftVelocity=0.8, rightVelocity=1.2)
    return result


def document(differential=False):
    return {
        "name": "Path",
        "version": 4,
        "output": {
            "sampleType": "Differential" if differential else "Holonomic",
            "waypoints": [0.0, 0.5, 1.0],
            "intervals": [1, 1],
            "splits": [0, 1],
            "trajectory": {
                "samples": [
                    sample(0.0, differential),
                    sample(0.5, differential),
                    sample(1.0, differential),
                ]
            },
        },
        "events": [
            {
                "name": "boundary",
                "enabled": True,
                "from": {"targetTime": 0.5, "offset": {"val": 0.0}},
            },
            {
                "name": "disabled",
                "enabled": False,
                "from": {"targetTime": None, "offset": {"val": None}},
            },
            {
                "name": "unresolved",
                "enabled": True,
                "from": {"targetTime": 0.5, "offset": {"val": None}},
            },
            {
                "name": "outside",
                "enabled": True,
                "from": {"targetTime": 1.0, "offset": {"val": 0.5}},
            },
        ],
    }


@pytest.mark.parametrize("differential", [False, True])
def test_load_v4_wpilib_samples_and_split_events(monkeypatch, differential):
    warnings = []
    monkeypatch.setattr(
        choreo, "report_warning", lambda message, trace: warnings.append(message)
    )
    loader = (
        choreo.load_differential_trajectory_string
        if differential
        else choreo.load_swerve_trajectory_string
    )
    trajectory = loader(json.dumps(document(differential)))
    sample_type = DifferentialSample if differential else HolonomicSample
    assert type(trajectory.samples[0]) is sample_type
    assert type(trajectory.sample_at(0.25)) is sample_type
    assert trajectory.sample_at(0.25).pose.x == pytest.approx(0.25)
    assert trajectory.events == [choreo.EventMarker(0.5, "boundary")]
    assert len(warnings) == 1 and "unresolved" in warnings[0]
    first, second = trajectory.get_split(0), trajectory.get_split(1)
    assert first.events == [choreo.EventMarker(0.5, "boundary")]
    assert second.events == [choreo.EventMarker(0.0, "boundary")]
    assert second.samples[0].time == 0.0
    assert second.samples[-1].time == 0.5
    assert trajectory.get_split(2) is None


def test_rejects_legacy_missing_wrong_type_and_malformed_output():
    data = document()
    data["version"] = 3
    with pytest.raises(ValueError, match="Wrong version"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    data["version"] = 4
    data["output"] = None
    with pytest.raises(ValueError, match="No generated"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    with pytest.raises(ValueError, match="Expected Differential"):
        choreo.load_differential_trajectory_string(json.dumps(document()))
    data = document()
    data["output"]["intervals"] = [1]
    with pytest.raises(ValueError, match="interval"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    data = document()
    data["output"]["splits"] = [0, 1, 1]
    with pytest.raises(ValueError, match="split"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    data = document()
    data["output"]["waypoints"][1] = 0.6
    with pytest.raises(ValueError, match="Waypoint timestamps"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    data = document()
    data["events"][0]["enabled"] = "false"
    with pytest.raises(ValueError, match="enabled flag"):
        choreo.load_swerve_trajectory_string(json.dumps(data))
    data = document()
    data["events"][0]["name"] = " "
    with pytest.raises(ValueError, match="event name"):
        choreo.load_swerve_trajectory_string(json.dumps(data))


def test_load_from_file(tmp_path, monkeypatch):
    monkeypatch.setattr(choreo, "report_warning", lambda message, trace: None)
    path = tmp_path / "Path.traj"
    path.write_text(json.dumps(document()), encoding="utf-8")
    trajectory = choreo.load_swerve_trajectory(str(path.with_suffix("")))
    assert trajectory.name == "Path"


def test_differential_interpolation_and_duplicate_timestamps():
    def make_sample(time, x, y, angle, omega, acceleration):
        return DifferentialSample(
            time,
            Pose2d(x, y, Rotation2d(angle)),
            ChassisVelocities(math.cos(angle), math.sin(angle), omega),
            ChassisAccelerations(acceleration, 0, acceleration),
            1,
            1,
        )

    start = make_sample(0, 0, 0, 0, 1, 0)
    duplicate = make_sample(0.5, 2, 3, 0.5, 1, 1)
    end = make_sample(1, 0, 0, 1, 1, 2)
    trajectory = DifferentialTrajectory(
        "Path", [start, make_sample(0.5, 0, 0, 0.5, 1, 1), duplicate, end], [0], []
    )
    middle = trajectory.sample_at(0.25)
    assert middle.pose.x == pytest.approx(math.sin(0.25), abs=1e-6)
    assert middle.pose.y == pytest.approx(1 - math.cos(0.25), abs=1e-6)
    assert middle.pose.rotation().radians() == pytest.approx(0.25)
    assert middle.velocity.vx == pytest.approx(math.cos(0.25))
    assert middle.acceleration.ax == pytest.approx(0.5)
    assert trajectory.sample_at(0.5).pose.x == 2
    assert trajectory.sample_at(float("nan")).time == 1


@pytest.mark.skipif(
    not os.environ.get("CHOREO_GENERATOR")
    or not os.environ.get("CHOREO_GENERATOR_FIXTURE"),
    reason="native generator and fixture are not configured",
)
@pytest.mark.parametrize("differential", [False, True])
def test_load_actual_generator_output(tmp_path, differential):
    subprocess.run([os.environ["CHOREO_GENERATOR_FIXTURE"], str(tmp_path)], check=True)
    project = json.loads((tmp_path / "schema-project.json").read_text())
    trajectory = json.loads((tmp_path / "schema-trajectory.json").read_text())
    first, last = trajectory["params"]["waypoints"]
    first["intervals"], first["overrideIntervals"] = 10, True
    last["pose"]["val"]["translation"]["x"] = 1
    if differential:
        project["config"]["driveType"] = "Differential"
        project["config"].pop("swerve")
        project["config"]["differential"] = {"trackwidth": 0.6}
    project_path, trajectory_path, output_path = (
        tmp_path / "input.chor",
        tmp_path / "input.traj",
        tmp_path / "output.traj",
    )
    project_path.write_text(json.dumps(project), encoding="utf-8")
    trajectory_path.write_text(json.dumps(trajectory), encoding="utf-8")
    subprocess.run(
        [
            os.environ["CHOREO_GENERATOR"],
            "--chor",
            str(project_path),
            "--trajectory",
            str(trajectory_path),
            "--output",
            str(output_path),
        ],
        check=True,
        capture_output=True,
        timeout=120,
    )
    loader = (
        choreo.load_differential_trajectory_string
        if differential
        else choreo.load_swerve_trajectory_string
    )
    loaded = loader(output_path.read_text(encoding="utf-8"))
    assert len(loaded.samples) == 11
    assert isinstance(
        loaded.samples[0], DifferentialSample if differential else HolonomicSample
    )
