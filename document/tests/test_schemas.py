import copy
import json
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource

DIRECTORY = Path(__file__).resolve().parents[1]
SCHEMAS = {
    path.name: json.loads(path.read_text(encoding="utf-8"))
    for path in (*DIRECTORY.glob("*.schema.json"), DIRECTORY / "schema.json")
}
REGISTRY = Registry().with_resources(
    (schema["$id"], Resource.from_contents(schema)) for schema in SCHEMAS.values()
)
UUID = "00000000-0000-4000-8000-000000000001"


def validator(schema_name, definition=None):
    schema = SCHEMAS[schema_name]
    if definition:
        schema = {"$ref": f"{schema['$id']}#/$defs/{definition}"}
    return Draft202012Validator(
        schema, registry=REGISTRY, format_checker=FormatChecker()
    )


def polygon(*vertices):
    return {"vertices": [{"x": x, "y": y} for x, y in vertices]}


POSITIONS = polygon((1, 1), (1, -1), (-1, -1), (-1, 1))


def robot_config(drive):
    drive_config = {
        "Differential": {"differential": {"trackwidth": 1}},
        "Swerve": {"swerve": {"positions": POSITIONS}},
        "Mecanum": {
            "mecanum": {
                "positions": {
                    "center": {
                        "translation": {"x": 0, "y": 0},
                        "rotation": {"radians": 0},
                    },
                    "xWidth": 2,
                    "yWidth": 2,
                }
            }
        },
    }
    return {
        "driveType": drive,
        "mass": 50,
        "inertia": 5,
        "gearing": 6,
        "radius": 0.05,
        "cof": 1,
        **copy.deepcopy(drive_config[drive]),
        "bumpers": copy.deepcopy(POSITIONS),
        "motor": {
            "freeSpeed": 100,
            "stallTorque": 1,
            "kT": 0.1,
            "kV": 0.1,
            "supplyLimit": 40,
            "statorLimit": 80,
        },
    }


def waypoint():
    return {
        "uuid": "00000000-0000-4000-8000-000000000002",
        "pose": {"exp": "Pose()", "val": None},
        "intervals": 0,
        "split": False,
        "fixTranslation": False,
        "fixHeading": False,
        "overrideIntervals": True,
    }


def sample(differential=False):
    result = {
        "time": 0,
        "pose": {"translation": {"x": 0, "y": 0}, "rotation": {"radians": 0}},
        "velocity": {"vx": 0, "vy": 0, "omega": 0},
        "acceleration": {"ax": 0, "ay": 0, "alpha": 0},
    }
    if differential:
        result.update(leftVelocity=0, rightVelocity=0)
    return result


class SchemaTests(unittest.TestCase):
    def assert_valid(self, schema_validator, value):
        errors = list(schema_validator.iter_errors(value))
        self.assertFalse(errors, "\n".join(error.message for error in errors))

    def test_schemas_and_references(self):
        def visit(value, resolver):
            if isinstance(value, dict):
                if "$ref" in value:
                    resolver.lookup(value["$ref"])
                for child in value.values():
                    visit(child, resolver)
            elif isinstance(value, list):
                for child in value:
                    visit(child, resolver)

        for name, schema in SCHEMAS.items():
            with self.subTest(schema=name):
                Draft202012Validator.check_schema(schema)
                visit(schema, REGISTRY.resolver(schema["$id"]))

    def test_expression_caches(self):
        for definition in (
            "Expr",
            "TranslationExpr",
            "RotationExpr",
            "PoseExpr",
            "RectangleExpr",
            "PolygonExpr",
            "EllipseExpr",
        ):
            with self.subTest(definition=definition):
                check = validator("shared.schema.json", definition)
                self.assert_valid(check, {"exp": "invalid draft", "val": None})
                self.assertFalse(check.is_valid({"exp": "draft"}))
                self.assertFalse(check.is_valid({"exp": "draft", "val": "invalid"}))
        self.assert_valid(
            validator("shared.schema.json", "PoseExpr"),
            {"exp": "Pose()", "val": sample()["pose"]},
        )

    def test_robot_drive_and_physical_validation(self):
        check = validator("project.schema.json", "RobotConfig")
        for drive in ("Swerve", "Mecanum", "Differential"):
            with self.subTest(drive=drive):
                self.assert_valid(check, robot_config(drive))
                for other in ("Swerve", "Mecanum", "Differential"):
                    if drive != other:
                        invalid = robot_config(drive)
                        invalid.update(
                            {
                                key: value
                                for key, value in robot_config(other).items()
                                if key in ("differential", "swerve", "mecanum")
                            }
                        )
                        self.assertFalse(check.is_valid(invalid))
                config = robot_config(drive)
                for key in ("differential", "swerve", "mecanum"):
                    config.pop(key, None)
                self.assertFalse(check.is_valid(config))
                config["unknownDrive"] = {}
                self.assertFalse(check.is_valid(config))

        config = robot_config("Swerve")
        config["driveType"] = "Mecanum"
        self.assertFalse(check.is_valid(config))
        config = robot_config("Swerve")
        config["differential"] = {"trackwidth": 1}
        self.assertFalse(check.is_valid(config))
        config = robot_config("Differential")
        config["differential"]["trackwidth"] = 0
        self.assertFalse(check.is_valid(config))
        config = robot_config("Swerve")
        config["wheels"] = {"swerve": config.pop("swerve")}
        self.assertFalse(check.is_valid(config))

        for key in ("mass", "inertia", "gearing", "radius", "cof"):
            with self.subTest(key=key):
                config = robot_config("Swerve")
                config[key] = 0
                self.assertFalse(check.is_valid(config))
        for key in robot_config("Swerve")["motor"]:
            with self.subTest(key=key):
                config = robot_config("Swerve")
                config["motor"][key] = 0
                self.assertFalse(check.is_valid(config))

        config = robot_config("Swerve")
        config["swerve"]["positions"]["vertices"].pop()
        self.assert_valid(check, config)
        config["swerve"]["positions"]["vertices"].pop()
        self.assertFalse(check.is_valid(config))
        config["swerve"]["positions"] = polygon(
            (0, 0), (2, 0), (1, 1), (2, 2), (0, 2)
        )
        self.assert_valid(check, config)
        config = robot_config("Swerve")
        config["bumpers"]["vertices"].append(config["bumpers"]["vertices"][0])
        self.assertFalse(check.is_valid(config))

    def test_mecanum_positions_require_a_nondegenerate_rectangle(self):
        check = validator("project.schema.json", "RobotConfig")
        config = robot_config("Mecanum")
        self.assert_valid(check, config)
        for key in ("xWidth", "yWidth"):
            for value in (0, -1):
                with self.subTest(key=key, value=value):
                    invalid = copy.deepcopy(config)
                    invalid["mecanum"]["positions"][key] = value
                    self.assertFalse(check.is_valid(invalid))
        invalid = copy.deepcopy(config)
        invalid["mecanum"]["positions"] = copy.deepcopy(POSITIONS)
        self.assertFalse(check.is_valid(invalid))
        invalid = copy.deepcopy(config)
        del invalid["mecanum"]["positions"]["center"]
        self.assertFalse(check.is_valid(invalid))

    def test_project_and_codegen(self):
        check = validator("project.schema.json")
        project = {
            "uuid": UUID,
            "name": "Example",
            "version": 4,
            "fieldId": "UnknownFieldPreserved",
            "variablesFile": "variables.chex",
            "config": None,
            "codegen": None,
        }
        self.assert_valid(check, project)
        self.assert_valid(validator("schema.json"), project)
        for path in ("variables.txt", "variables", "variables.chex.bak"):
            with self.subTest(path=path):
                invalid = copy.deepcopy(project)
                invalid["variablesFile"] = path
                self.assertFalse(check.is_valid(invalid))
        for language in ("Java", "C++", "Python"):
            with self.subTest(language=language):
                configured = copy.deepcopy(project)
                configured["config"] = robot_config("Mecanum")
                configured["codegen"] = {
                    "root": "../generated",
                    "language": language,
                    "genVars": True,
                    "genTrajData": False,
                }
                self.assert_valid(check, configured)
                configured["codegen"]["useChoreoLib"] = True
                self.assert_valid(check, configured)
                del configured["codegen"]["genVars"]
                self.assertFalse(check.is_valid(configured))
        invalid = copy.deepcopy(project)
        invalid["codegen"] = {
            "root": "../generated",
            "language": "Rust",
            "genVars": True,
            "genTrajData": True,
        }
        self.assertFalse(check.is_valid(invalid))
        for key in ("fieldId", "variablesFile"):
            invalid = copy.deepcopy(project)
            invalid[key] = ""
            self.assertFalse(check.is_valid(invalid))
        project["version"] = 3
        self.assertFalse(check.is_valid(project))

    def test_trajectory_drafts_markers_and_output(self):
        check = validator("trajectory.schema.json")
        params = {
            "waypoints": [],
            "constraints": [],
            "targetDt": {"exp": "", "val": None},
        }
        marker = {
            "uuid": "00000000-0000-4000-8000-000000000004",
            "name": "Score",
            "from": {
                "target": "first",
                "targetTime": None,
                "offset": {"exp": "invalid", "val": None},
            },
            "enabled": False,
        }
        trajectory = {
            "uuid": UUID,
            "name": "Example",
            "version": 4,
            "config": None,
            "snapshot": None,
            "params": params,
            "output": None,
            "events": [marker],
        }
        self.assert_valid(check, trajectory)
        self.assert_valid(validator("schema.json"), trajectory)
        trajectory["params"]["waypoints"] = [waypoint()]
        self.assert_valid(check, trajectory)
        invalid = copy.deepcopy(trajectory)
        invalid["version"] = 3
        self.assertFalse(check.is_valid(invalid))

        for update in ({"name": ""}, {"name": " Score "}, {"event": None}):
            invalid = copy.deepcopy(trajectory)
            invalid["events"][0].update(update)
            self.assertFalse(check.is_valid(invalid))
        invalid = copy.deepcopy(trajectory)
        del invalid["events"][0]["enabled"]
        self.assertFalse(check.is_valid(invalid))

        output_check = validator("trajectory.schema.json", "Output")
        output = {
            "sampleType": "Holonomic",
            "waypoints": [0, 1],
            "intervals": [10],
            "splits": [0],
            "trajectory": {"samples": [sample()]},
        }
        self.assert_valid(output_check, output)
        for field in ("sampleType", "trajectory"):
            invalid_output = copy.deepcopy(output)
            del invalid_output[field]
            self.assertFalse(output_check.is_valid(invalid_output))
        output["trajectory"]["samples"] = [sample(differential=True)]
        self.assertFalse(output_check.is_valid(output))
        output["sampleType"] = "Differential"
        output["trajectory"]["samples"] = [
            {**sample(differential=True), "time": i / 10} for i in range(11)
        ]
        self.assert_valid(output_check, output)
        first = waypoint()
        first["overrideIntervals"] = False
        first["pose"]["val"] = sample()["pose"]
        second = copy.deepcopy(first)
        second["uuid"] = "00000000-0000-4000-8000-000000000003"
        trajectory["params"]["waypoints"] = [first, second]
        trajectory["params"]["targetDt"] = {"exp": "0.1 s", "val": 0.1}
        trajectory["config"] = robot_config("Differential")
        trajectory["snapshot"] = copy.deepcopy(trajectory["params"])
        trajectory["output"] = copy.deepcopy(output)
        self.assert_valid(check, trajectory)
        self.assert_valid(validator("schema.json"), trajectory)
        output["trajectory"]["samples"] = [sample()]
        self.assertFalse(output_check.is_valid(output))
        output["trajectory"]["samples"] = []
        self.assert_valid(output_check, output)
        output["intervals"] = [0]
        self.assertFalse(output_check.is_valid(output))

    def test_point_at_uses_a_whole_translation_expression(self):
        check = validator("constraints.schema.json", "PointAt")
        point = {
            "type": "PointAt",
            "target": {"exp": "Translation()", "val": {"x": 0, "y": 0}},
            "tolerance": {"exp": "5 deg", "val": None},
            "heading": {
                "exp": "Rotation(90 deg)",
                "val": {"radians": 1.5707963267948966},
            },
        }
        self.assert_valid(check, point)
        del point["target"]
        point["x"] = {"exp": "0 m", "val": 0}
        point["y"] = {"exp": "0 m", "val": 0}
        self.assertFalse(check.is_valid(point))

    def test_point_at_requires_a_robot_local_rotation_instead_of_flip(self):
        check = validator("constraints.schema.json", "PointAt")
        point = {
            "type": "PointAt",
            "target": {"exp": "Translation()", "val": None},
            "tolerance": {"exp": "5 deg", "val": None},
            "heading": {"exp": "invalid draft", "val": None},
        }
        self.assert_valid(check, point)
        invalid = copy.deepcopy(point)
        invalid["heading"]["val"] = 0
        self.assertFalse(check.is_valid(invalid))
        invalid = copy.deepcopy(point)
        invalid["flip"] = False
        self.assertFalse(check.is_valid(invalid))
        del invalid["heading"]
        self.assertFalse(check.is_valid(invalid))
        del invalid["flip"]
        self.assertFalse(check.is_valid(invalid))


if __name__ == "__main__":
    unittest.main()
