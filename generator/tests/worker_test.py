import copy
import json
import math
import pathlib
import subprocess
import sys
import tempfile


def run_worker(executable, project, trajectory, directory, error=None):
    project_path = directory / "input.chor"
    trajectory_path = directory / "input.traj"
    output_path = directory / "output.traj"
    output_path.unlink(missing_ok=True)
    project_path.write_text(json.dumps(project), encoding="utf-8")
    trajectory_path.write_text(json.dumps(trajectory), encoding="utf-8")
    result = subprocess.run(
        [
            executable,
            "--chor",
            str(project_path),
            "--trajectory",
            str(trajectory_path),
            "--output",
            str(output_path),
        ],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=120,
        check=False,
    )
    if error is not None:
        assert result.returncode != 0
        assert error in result.stderr, result.stderr
        assert not output_path.exists()
        return result.stderr
    if result.returncode:
        raise AssertionError(f"worker failed:\n{result.stdout}\n{result.stderr}")
    return json.loads(output_path.read_text(encoding="utf-8"))


def main():
    worker, fixture = sys.argv[1:]
    with tempfile.TemporaryDirectory() as temp:
        directory = pathlib.Path(temp)
        subprocess.run([fixture, temp], check=True)
        project = json.loads((directory / "schema-project.json").read_text())
        trajectory = json.loads((directory / "schema-trajectory.json").read_text())
        first, last = trajectory["params"]["waypoints"]
        first["intervals"] = 10
        first["overrideIntervals"] = True
        first["split"] = True
        last["pose"]["exp"] = "Pose(1 m, 0 m)"
        last["pose"]["val"]["translation"]["x"] = 1
        last["split"] = True
        trajectory["events"][0]["enabled"] = True
        trajectory["events"][0]["from"]["target"] = "last"
        disabled = copy.deepcopy(trajectory["events"][0])
        disabled["uuid"] = "00000000-0000-4000-8000-000000000007"
        disabled["enabled"] = False
        disabled["from"]["target"] = {"uuid": "00000000-0000-4000-8000-000000000008"}
        disabled["from"]["offset"] = {"exp": "invalid", "val": None}
        disabled["from"]["targetTime"] = 1
        trajectory["events"].append(disabled)

        for drive_type in ("Swerve", "Differential"):
            project["config"]["driveType"] = drive_type
            drive_key = drive_type.lower()
            for key in ("swerve", "differential", "mecanum"):
                project["config"].pop(key, None)
            project["config"][drive_key] = (
                {
                    "positions": {
                        "vertices": [
                            {"x": 1, "y": 1},
                            {"x": 1, "y": -1},
                            {"x": -1, "y": -1},
                            {"x": -1, "y": 1},
                        ]
                    }
                }
                if drive_type == "Swerve"
                else {"trackwidth": 0.6}
            )
            result = run_worker(worker, project, trajectory, directory)
            output = result["output"]
            assert output["sampleType"] == (
                "Holonomic" if drive_type == "Swerve" else "Differential"
            )
            assert result["snapshot"] == trajectory["params"]
            assert output["intervals"] == [10]
            assert len(output["trajectory"]["samples"]) == 11
            assert output["waypoints"][0] == output["trajectory"]["samples"][0]["time"]
            assert output["waypoints"][1] == output["trajectory"]["samples"][10]["time"]
            assert output["splits"] == [0]
            assert result["events"][0]["from"]["targetTime"] == output["waypoints"][-1]
            assert result["events"][1]["from"]["targetTime"] is None

            multi = copy.deepcopy(trajectory)
            middle = copy.deepcopy(first)
            middle["uuid"] = "00000000-0000-4000-8000-000000000009"
            middle["pose"]["exp"] = "Pose(0.5 m, 0 m)"
            middle["pose"]["val"]["translation"]["x"] = 0.5
            middle["intervals"] = 4
            multi["params"]["waypoints"].insert(1, middle)
            multi["events"][0]["from"]["target"] = {"uuid": middle["uuid"]}
            result = run_worker(worker, project, multi, directory)
            output = result["output"]
            samples = output["trajectory"]["samples"]
            assert output["intervals"] == [10, 4]
            assert len(samples) == 15
            assert output["splits"] == [0, 10]
            assert output["waypoints"] == [
                samples[0]["time"],
                samples[10]["time"],
                samples[14]["time"],
            ]
            assert result["events"][0]["from"]["targetTime"] == samples[10]["time"]

            heading_only = copy.deepcopy(multi)
            heading_only["params"]["waypoints"][1]["fixTranslation"] = False
            try:
                result = run_worker(worker, project, heading_only, directory)
            except AssertionError as error:
                raise AssertionError(f"{drive_type} heading-only: {error}") from error
            samples = result["output"]["trajectory"]["samples"]
            assert abs(samples[10]["pose"]["rotation"]["radians"]) < 1e-4
            assert not result["snapshot"]["waypoints"][1]["fixTranslation"]
            assert result["snapshot"]["waypoints"][1]["fixHeading"]

            constrained_heading = copy.deepcopy(multi)
            for waypoint in constrained_heading["params"]["waypoints"]:
                waypoint["intervals"] = 8
            constrained_heading["params"]["waypoints"][1]["fixHeading"] = False
            constrained_heading["params"]["constraints"] = [
                {
                    "uuid": "00000000-0000-4000-8000-000000000010",
                    "enabled": True,
                    "from": {"uuid": middle["uuid"]},
                    "data": {
                        "type": "Heading",
                        "heading": {
                            "exp": "Rotation(90 deg)",
                            "val": {"radians": math.pi / 2},
                        },
                        "tolerance": {"exp": "0 deg", "val": 0},
                    },
                }
            ]
            result = run_worker(worker, project, constrained_heading, directory)
            samples = result["output"]["trajectory"]["samples"]
            assert abs(samples[8]["pose"]["rotation"]["radians"] - math.pi / 2) < 1e-3
            assert result["snapshot"] == constrained_heading["params"]

            point_at = copy.deepcopy(constrained_heading)
            point_at["params"]["constraints"][0]["data"] = {
                "type": "PointAt",
                "target": {"exp": "Translation(1.5 m, 0 m)", "val": {"x": 1.5, "y": 0}},
                "heading": {
                    "exp": "Rotation(-90 deg)",
                    "val": {"radians": -math.pi / 2},
                },
                "tolerance": {"exp": "1 deg", "val": math.pi / 180},
            }
            result = run_worker(worker, project, point_at, directory)
            samples = result["output"]["trajectory"]["samples"]
            assert abs(samples[8]["pose"]["rotation"]["radians"] - math.pi / 2) < 0.02
            assert result["snapshot"] == point_at["params"]

            constant_heading = copy.deepcopy(constrained_heading)
            constant_heading["params"]["waypoints"][1]["pose"]["val"]["rotation"][
                "radians"
            ] = math.pi / 2
            constant_heading["params"]["constraints"] = [
                {
                    "uuid": "00000000-0000-4000-8000-000000000012",
                    "enabled": True,
                    "from": "last",
                    "to": "first",
                    "data": {
                        "type": "MaxAngularVelocity",
                        "max": {"exp": "0 rad/s", "val": 0},
                    },
                }
            ]
            result = run_worker(worker, project, constant_heading, directory)
            samples = result["output"]["trajectory"]["samples"]
            assert all(
                abs(sample["pose"]["rotation"]["radians"]) < 1e-3 for sample in samples
            )
            assert result["snapshot"] == constant_heading["params"]

        swerve_project = copy.deepcopy(project)
        swerve_project["config"]["driveType"] = "Swerve"
        swerve_project["config"].pop("differential", None)
        swerve_project["config"]["cof"] = 0.2
        swerve_project["config"]["motor"]["stallTorque"] = 100
        traction_path = copy.deepcopy(trajectory)
        traction_path["events"] = []
        traction_path["params"]["waypoints"][1]["pose"]["val"]["translation"]["x"] = 2
        traction_path["params"]["constraints"] = [
            {
                "uuid": f"00000000-0000-4000-8000-00000000002{index}",
                "enabled": True,
                "from": anchor,
                "data": {"type": "StopPoint"},
            }
            for index, anchor in enumerate(("first", "last"))
        ]
        for module_count in (3, 6):
            swerve_project["config"]["swerve"] = {
                "positions": {
                    "vertices": [
                        {
                            "x": 0.5 * math.cos(2 * math.pi * index / module_count),
                            "y": 0.5 * math.sin(2 * math.pi * index / module_count),
                        }
                        for index in range(module_count)
                    ]
                }
            }
            result = run_worker(worker, swerve_project, traction_path, directory)
            maximum = max(
                math.hypot(sample["acceleration"]["ax"], sample["acceleration"]["ay"])
                for sample in result["output"]["trajectory"]["samples"]
            )
            assert 1.8 < maximum < 2.0, (module_count, maximum)

        infeasible = copy.deepcopy(trajectory)
        infeasible["params"]["constraints"] = [
            {
                "uuid": "00000000-0000-4000-8000-000000000011",
                "enabled": True,
                "from": "first",
                "data": {
                    "type": "Heading",
                    "heading": {
                        "exp": "Rotation(90 deg)",
                        "val": {"radians": math.pi / 2},
                    },
                    "tolerance": {"exp": "0 deg", "val": 0},
                },
            }
        ]
        stderr = run_worker(
            worker, project, infeasible, directory, "Trajectory generation failed: "
        )
        assert any(
            f"Trajectory generation failed: {reason}" in stderr
            for reason in (
                "too few degrees of freedom",
                "locally infeasible",
                "globally infeasible",
                "factorization failed",
                "line search failed",
                "feasibility restoration failed",
                "nonfinite initial guess",
                "diverging iterates",
                "max iterations exceeded",
                "timeout",
            )
        ), stderr

        automatic = copy.deepcopy(trajectory)
        automatic["params"]["waypoints"][0]["overrideIntervals"] = False
        automatic["params"]["targetDt"]["val"] = 0.2
        short = run_worker(worker, project, automatic, directory)
        automatic["params"]["waypoints"][1]["pose"]["val"]["translation"]["x"] = 2
        long = run_worker(worker, project, automatic, directory)
        assert 0 < short["output"]["intervals"][0] < long["output"]["intervals"][0]
        assert short["snapshot"]["waypoints"][0]["intervals"] == 10
        assert long["snapshot"]["waypoints"][0]["intervals"] == 10
        automatic["params"]["targetDt"]["val"] = 5
        wide = run_worker(worker, project, automatic, directory)
        project["config"]["differential"]["trackwidth"] = 0.3
        narrow = run_worker(worker, project, automatic, directory)
        assert wide["output"]["intervals"][0] < narrow["output"]["intervals"][0], (
            wide["output"]["intervals"],
            narrow["output"]["intervals"],
            project["config"],
        )

        invalid = copy.deepcopy(trajectory)
        invalid["params"]["waypoints"][0]["pose"]["val"] = None
        run_worker(worker, project, invalid, directory, "Waypoint pose")
        invalid = copy.deepcopy(trajectory)
        invalid["params"]["waypoints"][0]["intervals"] = 0
        run_worker(worker, project, invalid, directory, "interval count")
        invalid = copy.deepcopy(trajectory)
        invalid["events"][0]["name"] = "   "
        run_worker(
            worker,
            project,
            invalid,
            directory,
            "event name must be nonempty and trimmed",
        )
        project["config"]["driveType"] = "Mecanum"
        project["config"].pop("differential", None)
        project["config"]["mecanum"] = {
            "positions": {
                "center": {
                    "translation": {"x": 0, "y": 0},
                    "rotation": {"radians": 0},
                },
                "xWidth": 1,
                "yWidth": 0.6,
            }
        }
        run_worker(worker, project, trajectory, directory, "Unsupported drive type")


if __name__ == "__main__":
    main()
