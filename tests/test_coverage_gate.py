"""Public CLI regressions for LLVM's two switch-default counter orientations."""

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


GATE = Path(__file__).resolve().parents[1] / "tools/check-firmware-coverage.py"
SWITCH_LINE, OTHER_BRANCH_LINE = 2, 5
BOILER = """void update() {
    switch (internalState)
    {
    case State::Reading:
        if (lastReadingFull)
            fill();
    }
}
"""
# The gate finds src/ next to its own directory, so a copy of it checks this tree.
REPORTED = ("state/BoilerStateHandler.cpp", "state/GroupHeadStateHandler.cpp", "ble/Ble.cpp",
            "input/matrix/LaCimbaliM29ButtonMatrixHandler.cpp", "utils/noop.cpp", "network/Settings.h", "main.cpp")


class CoverageGateTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve() / "project"
        for name in (*REPORTED, "state/GroupHeadStateHandler.h"):
            path = self.root / "src" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(BOILER)
        (self.root / "README.md").touch()
        (self.root / "tools").mkdir()
        shutil.copy(GATE, self.root / "tools")

    def report(self, counters):
        files = [{
            "filename": str(self.root / "src" / name),
            "summary": {metric: {"count": 1, "covered": 1}
                        for metric in ("lines", "functions", "regions")},
            "branches": [],
        } for name in REPORTED]
        for file in files:
            file["summary"]["branches"] = {"count": 0, "covered": 0}
        # Minimized from GitHub LLVM 18: [99, 21, 99, 34, 0, 162, 0, 0, 4].
        # Newer local LLVM reports the same location with [162, 0] counters.
        files[0]["branches"] = [[SWITCH_LINE, 21, SWITCH_LINE, 34, *counters, 0, 0, 4]]
        files[0]["summary"]["branches"] = {"count": 2, "covered": sum(count > 0 for count in counters)}
        return {"data": [{"files": files, "functions": []}]}

    def check(self, report):
        return subprocess.run(
            [sys.executable, str(self.root / "tools" / GATE.name), "RANCILIO_S27"],
            input=json.dumps(report), capture_output=True, text=True, check=False,
        )

    def test_accepts_both_llvm_default_counter_orders(self):
        for counters in ([0, 162], [162, 0]):
            with self.subTest(counters=counters):
                result = self.check(self.report(counters))
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("UNREACHABLE (not covered)", result.stdout)

    def test_accepts_reports_through_a_symlinked_checkout(self):
        with tempfile.TemporaryDirectory() as tmp:
            link = Path(tmp) / "checkout"
            link.symlink_to(self.root, target_is_directory=True)
            report = self.report([0, 162])
            for file in report["data"][0]["files"]:
                file["filename"] = str(link / Path(file["filename"]).relative_to(self.root))
            result = self.check(report)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(f"UNREACHABLE (not covered): state/BoilerStateHandler.cpp:{SWITCH_LINE}", result.stdout)

    def test_rejects_paths_outside_the_source_inventory(self):
        for name in ('README.md', 'missing.cpp'):
            with self.subTest(name=name):
                report = self.report([0, 162])
                report['data'][0]['files'][0]['filename'] = str(self.root / 'src' / '..' / name)
                result = self.check(report)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stderr.strip(), 'Unexpected source in coverage report')

    def test_rejects_another_uncovered_branch(self):
        for counters in ([0, 162], [162, 0]):
            with self.subTest(counters=counters):
                report = self.report(counters)
                boiler = report["data"][0]["files"][0]
                boiler["branches"].append([OTHER_BRANCH_LINE, 21, OTHER_BRANCH_LINE, 36, 0, 12, 0, 0, 4])
                boiler["summary"]["branches"] = {"count": 4, "covered": 2}
                result = self.check(report)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("branches 2/4 (1 unreachable)", result.stderr)

    def test_rejects_an_unexecuted_switch(self):
        result = self.check(self.report([0, 0]))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("branches 0/2 (0 unreachable)", result.stderr)

    def test_rejects_the_same_branch_in_a_different_header(self):
        report = self.report([0, 162])
        files = report["data"][0]["files"]
        files[1]["branches"] = files[0]["branches"]
        files[1]["summary"]["branches"] = {"count": 2, "covered": 1}
        result = self.check(report)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("GroupHeadStateHandler.cpp: branches 1/2 (0 unreachable)", result.stderr)

    def test_rejects_uncovered_lines_functions_and_regions(self):
        for metric in ("lines", "functions", "regions"):
            with self.subTest(metric=metric):
                report = self.report([0, 162])
                report["data"][0]["files"][0]["summary"][metric] = {"count": 2, "covered": 1}
                result = self.check(report)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(f"BoilerStateHandler.cpp: {metric} 1/2", result.stderr)

    def test_rejects_executable_code_in_a_header(self):
        report = self.report([0, 162])
        report["data"][0]["files"].append({
            "filename": str(self.root / "src/state/GroupHeadStateHandler.h"),
            "summary": {metric: {"count": 1, "covered": 1}
                        for metric in ("lines", "functions", "regions", "branches")},
            "branches": [],
        })
        result = self.check(report)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("state/GroupHeadStateHandler.h: executable code in a header", result.stderr)

    def test_requires_adapter_coverage(self):
        report = self.report([0, 162])
        files = report["data"][0]["files"]
        files[:] = [f for f in files if not f["filename"].endswith(("/Ble.cpp", "/Settings.h"))]
        result = self.check(report)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing coverage: ble/Ble.cpp", result.stderr)
        self.assertIn("Missing coverage: network/Settings.h", result.stderr)

    def test_rejects_a_missing_header(self):
        report = self.report([0, 162])
        report["data"][0]["files"].pop()
        result = self.check(report)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing coverage: main.cpp", result.stderr)


if __name__ == "__main__":
    unittest.main()
