#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

MODULE = Path(__file__).resolve().parents[1] / "profile_replay.py"
spec = importlib.util.spec_from_file_location("profile_replay", MODULE)
replay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(replay)


class ReplayTests(unittest.TestCase):
    def test_axes_fail_closed(self):
        self.assertEqual(replay.parse_overrides(["screenModes=16", "richTextMetrics=0"]),
                         {"screenModes": 16, "richTextMetrics": 0})
        for fields in (["generation=1.680"], ["tagShift=28"], ["seSlots=64"],
                       ["screenModes=16", "screenModes=0"], ["spriteBitmapQuery=true"]):
            with self.assertRaises(ValueError):
                replay.parse_overrides(fields)

    def test_input_identity_and_escape(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw = b"sample"
            (root / "0._bp").write_bytes(raw)
            manifest = {"schema": "openbgi-program-snapshot-v1", "programs": [{
                "path": "0._bp", "logicalName": "ipl._bp", "source": "system.arc / ipl._bp",
                "bytes": len(raw), "sha256": hashlib.sha256(raw).hexdigest()}]}
            file = root / "manifest.json"
            file.write_text(json.dumps(manifest))
            self.assertEqual(len(replay.snapshot(file)[1]), 1)
            (root / "0._bp").write_bytes(b"tamper")
            with self.assertRaises(ValueError):
                replay.snapshot(file)
            manifest["programs"][0]["path"] = "../escape"
            file.write_text(json.dumps(manifest))
            with self.assertRaises(ValueError):
                replay.snapshot(file)

    def test_replay_freezes_verified_bytes_and_identities(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            program = root / "0._bp"
            config = root / "games.json"
            analyzer = root / "analyzer.exe"
            original = [b"sample", b"{}", b"original analyzer"]
            for file, payload in zip((program, config, analyzer), original):
                file.write_bytes(payload)
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps({"schema": "openbgi-program-snapshot-v1",
                "configSha256": replay.digest(original[1]), "programs": [{
                "path": program.name, "logicalName": "ipl._bp", "source": "fixture",
                "bytes": len(original[0]), "sha256": replay.digest(original[0])}]}))
            args = SimpleNamespace(analyzer=str(analyzer), manifest=str(manifest), games=str(config),
                                   all_profiles=False, profile=["base"], set=[], propose=False)
            checked = replay._snapshot_bytes
            def validate_then_mutate(path):
                verified = checked(path)
                program.write_bytes(b"changed after verification")
                analyzer.write_bytes(b"changed after verification")
                return verified
            bounded = replay.read_bounded
            def read_then_mutate(path, limit, message):
                payload = bounded(path, limit, message)
                if path == config:
                    config.write_bytes(b"changed after verification")
                return payload
            calls = []
            private_paths = []
            def invoke_copy(executable, arguments, *, host_directory):
                self.assertEqual(host_directory, root)
                paths = [Path(executable), Path(arguments[arguments.index("--games") + 1])]
                if "--profile" in arguments:
                    paths.append(Path(arguments[-1]))
                self.assertTrue(all(path.parent != root for path in paths))
                private_paths.extend(paths)
                # A real child process reads the paths that would reach the analyzer.
                observed = json.loads(subprocess.check_output([sys.executable, "-c",
                    "import json,sys; from pathlib import Path; print(json.dumps([Path(p).read_bytes().hex() for p in sys.argv[1:]]))",
                    *map(str, paths)], text=True))
                expected = [original[2], original[1]] + ([original[0]] if len(paths) == 3 else [])
                self.assertEqual(observed, [payload.hex() for payload in expected])
                self.assertTrue(Path(executable).stat().st_mode & 0o100)
                calls.append(arguments)
                # Even edits to private copies cannot influence the next invocation.
                for path in paths:
                    path.chmod(0o600)
                    path.write_bytes(b"changed by analyzer")
                base = {"name": "base"}
                if "--profiles" in arguments:
                    return {"profiles": [base]}
                return {"effectiveProfile": base, "programs": [{"name": paths[-1].name,
                    "analyzable": True, "instructions": 1, "problems": 0, "issueTotal": 0,
                    "issues": [], "evidenceTotal": 0, "evidence": []}], "echo": str(paths[-1])}
            with patch.object(replay, "_snapshot_bytes", side_effect=validate_then_mutate), \
                 patch.object(replay, "read_bounded", side_effect=read_then_mutate), \
                 patch.object(replay, "invoke", side_effect=invoke_copy):
                report = replay.run_replay(args)
            self.assertEqual(len(calls), 3)
            self.assertTrue(report["replays"][0]["repeatEquivalent"])
            self.assertEqual(report["analyzerSha256"], replay.digest(original[2]))
            self.assertEqual(report["configSha256"], replay.digest(original[1]))
            self.assertEqual(report["inputs"][0]["sha256"], replay.digest(original[0]))
            self.assertTrue(all(not path.exists() for path in private_paths))
            self.assertNotIn("profile-replay-", json.dumps(report))

    def test_repeat_still_rejects_changed_results(self):
        args = SimpleNamespace(all_profiles=False, profile=["base"], set=[], propose=False)
        responses = iter([{"profiles": [{"name": "base"}]}, {"observation": 1}, {"observation": 2}])
        with self.assertRaisesRegex(ValueError, "non-deterministic no-override replay"):
            replay._run_verified(args, {}, [], [], "manifest", None, "analyzer", [],
                                 lambda arguments: next(responses))

    def test_input_size_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "large"
            path.write_bytes(b"12345")
            with self.assertRaisesRegex(ValueError, "too large"):
                replay.read_bounded(path, 4, "too large")
            self.assertEqual(replay.read_bounded(path, 5, "too large"), b"12345")
            # A changed stat cannot make an oversized actual read acceptable.
            with patch.object(replay.os, "fstat", return_value=SimpleNamespace(st_size=0)):
                with self.assertRaisesRegex(ValueError, "too large"):
                    replay.read_bounded(path, 4, "too large")
            self.assertEqual(replay.MAX_ANALYZER_BYTES, 256 * 1024 * 1024)
            self.assertEqual(replay.MAX_CONFIG_BYTES, 256 * 1024)

    def test_invoke_bounds_stdout_and_stderr(self):
        with patch.object(replay, "MAX_REPLY_BYTES", 100), patch.object(replay, "MAX_STDERR_BYTES", 50):
            for script, error in (("print('x'*101)", "reply too large"),
                                  ("import sys; sys.stderr.write('x'*51)", "stderr too large")):
                with self.assertRaisesRegex(ValueError, error):
                    replay.invoke(sys.executable, ["-c", script])
            self.assertEqual(replay.invoke(sys.executable, ["-c", "print('{\\\"ok\\\":true}')"]), {"ok": True})
            with self.assertRaisesRegex(ValueError, "analyzer failed: failure"):
                replay.invoke(sys.executable, ["-c", "import sys; sys.stderr.write('failure'); sys.exit(1)"])

    def test_invoke_timeout_kills_and_reaps(self):
        with patch.object(replay.subprocess, "Popen") as popen:
            process = popen.return_value.__enter__.return_value
            process.wait.side_effect = [subprocess.TimeoutExpired("analyzer", 120), 0]
            with self.assertRaises(subprocess.TimeoutExpired):
                replay.invoke("analyzer", [])
            process.kill.assert_called_once_with()
            self.assertEqual(process.wait.call_count, 2)
            process.wait.assert_any_call(timeout=120)

    def test_candidate_authority_and_failures(self):
        identities = [{"sha256": "abc", "logicalName": "environ._bp"}]
        base = {"programs": [{"analyzable": True, "instructions": 4, "problems": 0,
            "issueTotal": 1, "issues": [{"kind": 4}], "evidence": [
                {"kind": 1, "opcode": 0x8060, "offset": 12, "value": (1 << 7) | (1 << 8), "aux": 8},
                {"kind": 2, "opcode": 8, "offset": 20, "value": 0x4000000, "aux": 4}]}]}
        reasons = replay.display_proposal(base, identities)
        self.assertEqual(len(reasons), 1)
        self.assertEqual(reasons[0]["confidence"], "low-conditional")
        self.assertTrue(replay.structurally_complete(base))
        base["programs"][0]["issues"].append({"kind": 2})
        self.assertFalse(replay.structurally_complete(base))
        base["programs"][0]["analyzable"] = False
        self.assertFalse(replay.structurally_complete(base))

    def test_offline_se_proposal_bounds_and_authority(self):
        ids = [{"sha256": "example", "logicalName": "environ._bp"}]
        evidence = {"kind": 4, "opcode": 0xa009, "offset": 0x45d, "value": 78, "aux": 64, "confidence": 1}
        program = {"analyzable": True, "instructions": 6, "problems": 0, "issueTotal": 1,
                   "issues": [{"kind": 5, "opcode": 0xa009, "offset": 0x45d}], "evidence": [evidence]}
        run = {"programs": [program]}
        self.assertTrue(replay.structurally_complete(run))
        reason, = replay.se_proposal(run, ids)
        self.assertEqual((reason["capability"], reason["minimumSlotCount"], reason["confidence"]),
                         ("seSlots", 79, "low-conditional"))
        evidence["value"] = 127
        self.assertEqual(replay.se_proposal(run, ids)[0]["minimumSlotCount"], 128)
        for value in (0, 63, 128, 129, -1, True):
            with self.subTest(value=value):
                evidence["value"] = value
                self.assertEqual(replay.se_proposal(run, ids), [])
        evidence["value"] = 78
        evidence["aux"] = 128
        self.assertEqual(replay.se_proposal(run, ids), [])
        evidence["aux"] = 64
        program["issues"][0]["kind"] = 2
        self.assertEqual(replay.se_proposal(run, ids), [])
        program["issues"] = []
        program["analyzable"] = False
        self.assertEqual(replay.se_proposal(run, ids), [])
        program["analyzable"] = True
        program["evidence"] = []
        self.assertEqual(replay.se_proposal(run, ids), [])

    def test_se_variant_keeps_other_profile_axes(self):
        base = {key: 0 for key in ("generation", "compat", "tagShift", "tagCode", "tagData", "tagHeap",
                    "dynFirst", "dynCount", "heapLimit", "bootCode", "bootData", *replay.AXES)}
        base["name"] = "base"
        identities = [{"sha256": "a", "logicalName": "environ._bp"}]
        args = SimpleNamespace(all_profiles=False, profile=["base"], set=[], propose=True)
        calls = []
        def invoke(arguments):
            if arguments == ["--profiles"]:
                return {"profiles": [base]}
            changes = replay.parse_overrides([arguments[i + 1] for i,x in enumerate(arguments) if x == "--set"])
            calls.append(changes)
            effective = dict(base, **changes)
            ext = changes.get("seSlots") == 128
            return {"effectiveProfile": effective, "baseProfile": "base", "overrides": changes,
                    "programs": [{"analyzable": True, "instructions": 6, "problems": 0,
                      "issueTotal": 0 if ext else 1, "issues": [] if ext else [{"kind": 5, "opcode": 0xa009}],
                      "evidenceTotal": 1, "evidence": [{"kind": 4, "opcode": 0xa009, "offset": 2,
                        "value": 78, "aux": 128 if ext else 64, "confidence": 1}]}]}
        report = replay._run_verified(args, {}, ["fixture"], identities, "manifest", None, "analyzer", [], invoke)
        self.assertEqual(calls, [{}, {}, {"seSlots": 128}, {"seSlots": 128}])
        variant = report["replays"][1]
        self.assertEqual(variant["overrides"], {"seSlots": 128})
        self.assertEqual(variant["result"]["effectiveProfile"]["screenModes"], 0)
        self.assertFalse(report["selectionApplied"])
        self.assertFalse(report["runtimeVerified"])


if __name__ == "__main__":
    unittest.main()
