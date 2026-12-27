import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
TARGETS = (
    Path("document", "ts", "src", "ProjectSchemaVersion.ts"),
    Path("document", "cpp", "include", "choreo", "document", "project_schema_version.hpp"),
)


class ProjectSchemaUpdaterTests(unittest.TestCase):
    def test_updates_shared_constants_and_rejects_invalid_versions(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / "update_project_schema.py"
            shutil.copyfile(ROOT / script.name, script)
            for target in TARGETS:
                (root / target).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / target, root / target)
            original = [(root / target).read_bytes() for target in TARGETS]
            version = re.search(rb"PROJECT_SCHEMA_VERSION = (\d+);", original[0])
            self.assertIsNotNone(version)

            subprocess.run([sys.executable, str(script), "17"], check=True)
            self.assertIn(
                "PROJECT_SCHEMA_VERSION = 17;", (root / TARGETS[0]).read_text()
            )
            self.assertIn(
                "kProjectSchemaVersion = 17;", (root / TARGETS[1]).read_text()
            )
            before = [(root / target).read_bytes() for target in TARGETS]

            for invalid in ("-1", "4294967296"):
                with self.subTest(version=invalid):
                    result = subprocess.run(
                        [sys.executable, str(script), invalid],
                        capture_output=True,
                        text=True,
                    )
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("unsigned 32-bit", result.stderr)
                    self.assertEqual(
                        before, [(root / target).read_bytes() for target in TARGETS]
                    )

            subprocess.run(
                [sys.executable, str(script), version.group(1).decode()], check=True
            )
            self.assertEqual(original, [(root / target).read_bytes() for target in TARGETS])


if __name__ == "__main__":
    unittest.main()
