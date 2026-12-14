import json
import re
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator, FormatChecker
from referencing import Registry, Resource

ROOT = Path(__file__).resolve().parents[2]
API_PATH = ROOT / "api" / "openapi.json"
API = json.loads(API_PATH.read_text(encoding="utf-8"))
API_URI = API_PATH.as_uri()
resources = [
    (
        API_URI,
        Resource.from_contents(
            {**API, "$schema": "https://json-schema.org/draft/2020-12/schema"}
        ),
    )
]
for path in (ROOT / "document").glob("*.schema.json"):
    schema = json.loads(path.read_text(encoding="utf-8"))
    resource = Resource.from_contents(schema)
    resources.extend([(path.as_uri(), resource), (schema["$id"], resource)])
REGISTRY = Registry().with_resources(resources)
UUID = "00000000-0000-4000-8000-000000000001"


def validator(definition):
    return Draft202012Validator(
        {"$ref": f"{API_URI}#/components/schemas/{definition}"},
        registry=REGISTRY,
        format_checker=FormatChecker(),
    )


class ApiSchemaTests(unittest.TestCase):
    def test_waypoint_creation_supports_relative_insertion(self):
        operation = API["paths"][
            "/api/v1/projects/{projectId}/trajectories/{trajectoryId}/waypoints"
        ]["post"]
        positions = {
            parameter["name"]: parameter
            for parameter in operation["parameters"]
            if parameter.get("in") == "query"
        }
        self.assertEqual(set(positions), {"beforeWaypointId", "afterWaypointId"})
        for parameter in positions.values():
            self.assertFalse(parameter["required"])
            check = Draft202012Validator(
                {"$ref": API_URI + parameter["schema"]["$ref"]},
                registry=REGISTRY,
                format_checker=FormatChecker(),
            )
            self.assertTrue(check.is_valid(UUID))
            self.assertFalse(check.is_valid("not-a-uuid"))
        schema = operation["requestBody"]["content"]["application/json"]["schema"]
        self.assertEqual(schema["$ref"], "#/components/schemas/Waypoint")
        for status in ("400", "404"):
            self.assertEqual(
                operation["responses"][status]["$ref"],
                "#/components/responses/ApiError",
            )
        self.assertEqual(
            operation["responses"]["409"]["$ref"],
            "#/components/responses/RevisionConflict",
        )

    def test_api_paths_and_references(self):
        def visit(value):
            if isinstance(value, dict):
                if "$ref" in value:
                    REGISTRY.resolver(API_URI).lookup(value["$ref"])
                for child in value.values():
                    visit(child)
            elif isinstance(value, list):
                for child in value:
                    visit(child)

        visit(API)
        operation_ids = []
        for path, methods in API["paths"].items():
            self.assertTrue(path.startswith("/"))
            for method, operation in methods.items():
                if method in ("parameters", "summary", "description", "servers"):
                    continue
                self.assertIn(
                    method,
                    (
                        "get",
                        "put",
                        "post",
                        "delete",
                        "options",
                        "head",
                        "patch",
                        "trace",
                    ),
                )
                operation_ids.append(operation["operationId"])
                for status in operation["responses"]:
                    self.assertRegex(status, re.compile(r"^(default|[1-5][0-9X]{2})$"))
        self.assertEqual(len(operation_ids), len(set(operation_ids)))

    def test_patch_operations_and_editable_paths(self):
        examples = {
            "ProjectPatch": [{"op": "replace", "path": "/codegen", "value": None}],
            "TrajectoryPatch": [
                {"op": "replace", "path": "/params/targetDt/exp", "value": "0.1 s"}
            ],
            "WaypointPatch": [
                {"op": "replace", "path": "/pose/exp", "value": "Pose()"}
            ],
            "ConstraintPatch": [{"op": "remove", "path": "/to"}],
            "EventMarkerPatch": [
                {"op": "replace", "path": "/from/offset/exp", "value": "1 s"}
            ],
        }
        for definition, patch in examples.items():
            with self.subTest(definition=definition):
                check = validator(definition)
                self.assertTrue(check.is_valid(patch))
                self.assertFalse(check.is_valid([{"op": "replace", "path": "/uuid"}]))
                self.assertFalse(
                    check.is_valid(
                        [{"op": "copy", "from": "/uuid", "path": patch[0]["path"]}]
                    )
                )
                self.assertFalse(check.is_valid([]))

        check = validator("ProjectPatch")
        for patch in (
            [{"op": "replace", "path": "/codegen"}],
            [{"op": "move", "path": "/name"}],
            [{"op": "replace", "path": "/codegen/~2", "value": None}],
            [{"op": "unknown", "path": "/name", "value": "x"}],
        ):
            self.assertFalse(check.is_valid(patch), patch)

        for path in API["paths"].values():
            if "patch" in path:
                self.assertIn(
                    "application/json-patch+json",
                    path["patch"]["requestBody"]["content"],
                )

    def test_persistence_failures_are_explicit(self):
        check = validator("MutationResult")
        result = {"requestId": UUID, "revision": 1}
        error = {"code": "SAVE_FAILED", "message": "Disk full"}
        for persistence in (
            {"status": "pending"},
            {"status": "persisted"},
            {"status": "failed", "error": error},
        ):
            self.assertTrue(check.is_valid({**result, "persistence": persistence}))
        for persistence in (
            {"status": "failed"},
            {"status": "persisted", "error": error},
        ):
            self.assertFalse(check.is_valid({**result, "persistence": persistence}))

        event = {
            "type": "session.persistence",
            "projectId": UUID,
            "revision": 1,
            "success": False,
        }
        events = validator("ServerEvent")
        self.assertFalse(events.is_valid(event))
        self.assertTrue(events.is_valid({**event, "error": error}))

    def test_operation_recovery_and_error_code(self):
        operation = {
            "type": "session.operation",
            "operationId": UUID,
            "operation": "shutdown",
            "status": "failed",
        }
        check = validator("SessionOperationEvent")
        self.assertFalse(check.is_valid(operation))
        self.assertTrue(
            check.is_valid(
                {
                    **operation,
                    "error": {"code": "SESSION_CHANGED", "message": "Changed"},
                }
            )
        )
        self.assertTrue(check.is_valid({**operation, "status": "queued"}))
        response = API["paths"]["/api/v1/session/operations/{operationId}"]["get"][
            "responses"
        ]["200"]["content"]["application/json"]["schema"]
        self.assertEqual(response["$ref"], "#/components/schemas/SessionOperationEvent")

    def test_config_validation_can_be_skipped(self):
        check = validator("VariablesDiagnostics")
        result = {"revision": 1, "diagnostics": []}
        self.assertFalse(check.is_valid(result))
        for status in ("valid", "invalid", "not_evaluated"):
            self.assertTrue(check.is_valid({**result, "configValidation": status}))
        self.assertFalse(check.is_valid({**result, "configValidation": "unknown"}))


if __name__ == "__main__":
    unittest.main()
