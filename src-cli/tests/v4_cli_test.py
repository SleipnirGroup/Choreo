import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


VARIABLES = """
distance: Length = 1 m;
namespace config {
  mass: Mass = 50 kg;
  inertia: MoI = 5 kg*m^2;
  gearing: Number = 6;
  radius: Length = 0.05 m;
  cof: Number = 1;
  bumpers: Polygon = [Translation(1 m, 1 m), Translation(1 m, -1 m),
                      Translation(-1 m, -1 m), Translation(-1 m, 1 m)];
  namespace differential { trackwidth: Length = 0.6 m; }
  namespace motor {
    freeSpeed: AngVel = 600 rad/s;
    stallTorque: Torque = 7 N*m;
    kT: KT = 0.02 N*m/A;
    k_V: KV = 0.02 V*s/rad;
    supplyLimit: Current = 40 A;
    statorLimit: Current = 80 A;
  }
}
"""


def write(path, value):
    path.write_text(json.dumps(value), encoding="utf-8")


def main():
    cli, server, worker, fixture = sys.argv[1:]
    env = os.environ.copy()
    env["CHOREO_EXPRESSION_SERVER"] = server
    env["CHOREO_GENERATOR"] = worker
    with tempfile.TemporaryDirectory(prefix="choreo-cli-test-") as temp:
        root = Path(temp)
        subprocess.run([fixture, temp], check=True)
        project = json.loads((root / "schema-project.json").read_text())
        trajectory = json.loads((root / "schema-trajectory.json").read_text())
        project["config"] = None
        project["codegen"] = {
            "root": "generated",
            "language": "Java",
            "namespace": "frc.robot",
            "genVars": True,
            "genTrajData": True,
            "useChoreoLib": False,
        }
        project_path = root / "Project.chor"
        variables_path = root / "variables.chex"
        write(project_path, project)
        variables_path.write_text(VARIABLES, encoding="utf-8")
        trajectory["name"] = "One"
        trajectory["config"] = trajectory["snapshot"] = trajectory["output"] = None
        first, last = trajectory["params"]["waypoints"]
        first["intervals"] = 10
        first["overrideIntervals"] = True
        last["pose"] = {"exp": "Pose(distance, 0 m)", "val": None}
        trajectory["params"]["constraints"] = []
        trajectory["events"][0]["enabled"] = True
        trajectory["events"][0]["from"]["target"] = "last"
        disabled = copy.deepcopy(trajectory["events"][0])
        disabled["uuid"] = "00000000-0000-4000-8000-000000000007"
        disabled["enabled"] = False
        disabled["from"]["offset"] = {"exp": "invalid(", "val": None}
        trajectory["events"].append(disabled)
        one_path = root / "One.traj"
        write(one_path, trajectory)
        other = copy.deepcopy(trajectory)
        other["uuid"] = "00000000-0000-4000-8000-000000000009"
        other["name"] = "Two"
        two_path = root / "Two.traj"
        write(two_path, other)

        def run(*args, success):
            result = subprocess.run(
                [cli, "--chor", str(project_path), "--generate", *args],
                env=env,
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=120,
                check=False,
            )
            assert (result.returncode == 0) == success, result.stdout + result.stderr
            return result

        run("--trajectory", "One", success=True)
        one = json.loads(one_path.read_text(encoding="utf-8"))
        assert one["params"]["waypoints"][1]["pose"]["val"]["translation"]["x"] == 1
        assert len(one["output"]["trajectory"]["samples"]) == 11
        assert one["events"][0]["from"]["targetTime"] == one["output"]["waypoints"][-1]
        assert one["events"][1]["from"]["offset"] == disabled["from"]["offset"]
        assert json.loads(two_path.read_text(encoding="utf-8")) == other
        assert "Distance distance" in (root / "generated" / "ChoreoVars.java").read_text()
        assert "ChoreoTraj One" in (root / "generated" / "ChoreoTraj.java").read_text()
        assert json.loads(project_path.read_text(encoding="utf-8")) == project

        result = run("--trajectory", "missing", success=False)
        assert "Unknown trajectories" in result.stderr
        env["CHOREO_GENERATOR"] = fixture
        result = run("--trajectory", "Two", success=False)
        assert "Generation failed" in result.stderr
        assert json.loads(two_path.read_text(encoding="utf-8")) == other
        env["CHOREO_GENERATOR"] = worker
        variables_path.write_text("invalid: Length = ;", encoding="utf-8")
        result = run("--trajectory", "Two", success=False)
        assert "Invalid variables document" in result.stderr
        assert json.loads(two_path.read_text(encoding="utf-8")) == other
        variables_path.write_text(VARIABLES, encoding="utf-8")

        result = run("--trajectory", "Two", success=True)
        assert "One: generated output may be stale" not in result.stdout + result.stderr
        run("--all-trajectory", success=True)
        two = json.loads(two_path.read_text(encoding="utf-8"))
        assert two["output"] is not None
        assert "ChoreoTraj Two" in (root / "generated" / "ChoreoTraj.java").read_text()
        other["uuid"] = one["uuid"]
        write(two_path, other)
        result = run("--all-trajectory", success=False)
        assert "Duplicate trajectory UUID" in result.stderr


if __name__ == "__main__":
    main()
