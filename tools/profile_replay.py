#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Bounded offline replay; runs only the caller-selected host analyzer, never game code."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

MAX_ANALYZER_BYTES = 256 * 1024 * 1024
MAX_CONFIG_BYTES = 256 * 1024
MAX_REPLY_BYTES = 16 * 1024 * 1024
MAX_STDERR_BYTES = 4000

AXES = {"screenModes": {0, 16}, "seSlots": {0, 128}, "richTextMetrics": {0, 1},
        "textLayoutQueryReversed": {0, 1}, "spriteBitmapQuery": {0, 1}}
MAX_PROGRAMS = 32
MAX_BYTES = 2 * 1024 * 1024


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_bounded(path, limit, message):
    # Bound the actual read too: a file can grow after stat.
    with path.open("rb") as source:
        if os.fstat(source.fileno()).st_size > limit:
            raise ValueError(message)
        raw = source.read(limit + 1)
    if len(raw) > limit:
        raise ValueError(message)
    return raw


def invoke(executable, arguments, *, host_directory=None):
    # Disk-backed streams prevent an untrusted reply from filling Python's heap.
    # These files can still grow on disk until the process exits or times out.
    with tempfile.TemporaryFile() as stdout, tempfile.TemporaryFile() as stderr:
        with subprocess.Popen([str(executable), *arguments], stdout=stdout, stderr=stderr,
                              cwd=host_directory) as process:
            try:
                process.wait(timeout=120)
            except BaseException:
                process.kill()
                process.wait()
                raise
        if os.fstat(stdout.fileno()).st_size > MAX_REPLY_BYTES:
            raise ValueError("analyzer reply too large")
        if os.fstat(stderr.fileno()).st_size > MAX_STDERR_BYTES:
            raise ValueError("analyzer stderr too large")
        if process.returncode:
            stderr.seek(0)
            raise ValueError("analyzer failed: " + stderr.read(MAX_STDERR_BYTES).decode("utf-8", errors="replace"))
        stdout.seek(0)
        return json.loads(stdout.read(MAX_REPLY_BYTES).decode("utf-8"))


def snapshot(path):
    # Preserve the public tuple API; replay additionally retains verified bytes.
    return _snapshot_bytes(path)[:4]


def _snapshot_bytes(path):
    raw = read_bounded(path, 1024 * 1024, "manifest too large")
    data = json.loads(raw)
    if data.get("core") not in (None, "openbgi-android/static"):
        raise ValueError("snapshot core does not match analyzer")
    if data.get("schema") != "openbgi-program-snapshot-v1":
        raise ValueError("unsupported snapshot schema")
    entries = data.get("programs", [])
    if not entries or len(entries) > MAX_PROGRAMS:
        raise ValueError("snapshot needs 1..32 programs")
    root, total, files, identities, payloads = path.parent.resolve(), 0, [], [], []
    seen = set()
    for entry in entries:
        relative = Path(entry["path"])
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError("snapshot path escapes root")
        file = (root / relative).resolve()
        if not file.is_relative_to(root) or file in seen:
            raise ValueError("snapshot path escapes root or repeats")
        seen.add(file)
        payload = read_bounded(file, MAX_BYTES - total, "snapshot byte budget exceeded")
        total += len(payload)
        if len(payload) > 8 * 1024 * 1024 or total > MAX_BYTES:
            raise ValueError("snapshot byte budget exceeded")
        if len(payload) != entry["bytes"] or digest(payload) != entry["sha256"]:
            raise ValueError("snapshot identity mismatch: " + entry["path"])
        files.append(str(file))
        payloads.append(payload)
        identities.append({key: entry[key] for key in ("path", "logicalName", "source", "sha256", "bytes")})
    return data, files, identities, digest(raw), payloads


def parse_overrides(values):
    result = {}
    for assignment in values:
        key, sep, value = assignment.partition("=")
        if not sep or key not in AXES or key in result:
            raise ValueError("unknown or duplicate capability: " + assignment)
        try:
            number = int(value)
        except ValueError:
            raise ValueError("non-integer capability: " + assignment) from None
        if number not in AXES[key] or str(number) != value:
            raise ValueError("unsupported capability value: " + assignment)
        result[key] = number
    return result


def structurally_complete(run):
    return bool(run.get("programs")) and all(
        p.get("analyzable") and p.get("instructions", 0) > 0 and not p.get("problems") and
        p.get("issueTotal") == len(p.get("issues", [])) and
        all(i["kind"] in (1, 3, 4, 5) for i in p.get("issues", []))
        for p in run["programs"])


def display_proposal(run, identities):
    reasons = []
    for i, program in enumerate(run["programs"]):
        for row in program.get("evidence", []):
            if row["kind"] == 1 and row["aux"] < 16 and row["value"] >> row["aux"]:
                reasons.append({"sampleSha256": identities[i]["sha256"], "logicalName": identities[i]["logicalName"],
                                "opcode": row["opcode"], "offset": row["offset"], "modeMask": row["value"],
                                "confidence": "low-conditional", "authority": "static", "capability": "screenModes"})
    return reasons


def se_proposal(run, identities):
    """A possible minimum slot count from bounded A009 operand evidence."""
    reasons = []
    for i, program in enumerate(run["programs"]):
        if not program.get("analyzable"):
            continue
        for row in program.get("evidence", []):
            if (row.get("kind") != 4 or row.get("opcode") != 0xa009 or
                    row.get("aux") != 64 or row.get("confidence") != 1 or
                    type(row.get("value")) is not int or not 64 <= row["value"] < 128):
                continue
            # An unavailable/undefined instruction needs more than a bigger table.
            if any(issue.get("opcode") == 0xa009 and issue.get("kind") in (1, 2, 3)
                   for issue in program.get("issues", [])):
                continue
            reasons.append({"sampleSha256": identities[i]["sha256"], "logicalName": identities[i]["logicalName"],
                            "opcode": row["opcode"], "offset": row["offset"], "slot": row["value"],
                            "minimumSlotCount": row["value"] + 1, "baseSlotCount": row["aux"],
                            "confidence": "low-conditional", "authority": "static", "capability": "seSlots"})
    return reasons


def run_replay(args):
    executable = Path(args.analyzer).resolve(strict=True)
    analyzer_bytes = read_bounded(executable, MAX_ANALYZER_BYTES, "analyzer too large")
    data, files, identities, manifest_hash, payloads = _snapshot_bytes(Path(args.manifest))
    config_bytes = None
    config_hash = None
    if args.games:
        config = Path(args.games).resolve(strict=True)
        config_bytes = read_bounded(config, MAX_CONFIG_BYTES, "configuration too large")
        config_hash = digest(config_bytes)
        expected = data.get("configSha256", "")
        if expected and expected != config_hash:
            raise ValueError("configuration does not match snapshot identity")
    elif data.get("configSha256"):
        raise ValueError("snapshot used external configuration; supply matching --games")
    with tempfile.TemporaryDirectory(prefix="profile-replay-") as directory:
        root = Path(directory)
        private_executable = root / "analyzer" / executable.name
        private_files = [root / "programs" / str(i) / Path(file).name for i, file in enumerate(files)]
        private_config = root / "config" / "games.json"
        copies = [(private_executable, analyzer_bytes, 0o500),
                  *[(file, payload, 0o400) for file, payload in zip(private_files, payloads)]]
        games = []
        if config_bytes is not None:
            copies.append((private_config, config_bytes, 0o400))
            games = ["--games", str(private_config)]

        def call(arguments):
            # Recreate from retained bytes for every invocation, including repeats.
            # Read-only mode also prevents accidental edits by a normal analyzer.
            for file, payload, mode in copies:
                file.parent.mkdir(parents=True, exist_ok=True)
                if file.exists():
                    file.chmod(0o600)
                    file.unlink()
                file.write_bytes(payload)
                file.chmod(mode)
            try:
                result = invoke(private_executable, arguments, host_directory=executable.parent)
            except (ValueError, OSError, subprocess.SubprocessError) as error:
                raise ValueError(_public_result(str(error), str(root))) from None
            return result

        report = _run_verified(args, data, [str(file) for file in private_files], identities,
                               manifest_hash, config_hash, digest(analyzer_bytes), games, call)
        # Compare the exact replies first; redact echoed argv only for serialization.
        return _public_result(report, str(root))


def _public_result(value, private_root):
    if isinstance(value, str):
        return value.replace(private_root, "<replay>").replace(private_root.replace("\\", "/"), "<replay>")
    if isinstance(value, list):
        return [_public_result(item, private_root) for item in value]
    if isinstance(value, dict):
        return {_public_result(key, private_root): _public_result(item, private_root) for key, item in value.items()}
    return value


def _run_verified(args, data, files, identities, manifest_hash, config_hash, analyzer_hash, games, call):
    profiles = call(["--profiles", *games])
    table = profiles["profiles"]
    names = [p["name"] for p in table]
    selected = names if args.all_profiles else args.profile
    if not selected:
        raise ValueError("select --profile or --all-profiles")
    if len(selected) != len(set(selected)) or any(name not in names for name in selected):
        raise ValueError("unknown or repeated base profile")
    overrides = parse_overrides(args.set)
    if args.all_profiles and overrides:
        raise ValueError("all-profile equivalence replay requires no overrides")
    replays = []
    for name in selected:
        baseline = call(["--profile", name, *games, *files])
        # An independent repeat binds determinism without normalizing away result fields.
        repeated = call(["--profile", name, *games, *files])
        if baseline != repeated:
            raise ValueError("non-deterministic no-override replay: " + name)
        if len(baseline.get("programs", [])) != len(identities):
            raise ValueError("analyzer omitted snapshot inputs")
        base = next(p for p in table if p["name"] == name)
        if baseline["effectiveProfile"] != base:
            raise ValueError("no-override profile differs from effective inventory: " + name)
        replays.append({"baseProfile": name, "overrides": {}, "reason": "unchanged effective profile",
                        "repeatEquivalent": True, "structurallyComplete": structurally_complete(baseline), "result": baseline})
        variants = []
        if overrides:
            variants.append((overrides, [{"authority": "caller-explicit", "confidence": "unverified",
                                         "capability": key, "value": value} for key, value in sorted(overrides.items())]))
        if args.propose:
            reasons = display_proposal(baseline, identities)
            if reasons and base["screenModes"] != 16:
                proposed = {"screenModes": 16}
                if proposed != overrides:
                    variants.append((proposed, reasons))
            reasons = se_proposal(baseline, identities)
            if reasons and base["seSlots"] == 0:
                proposed = {"seSlots": 128}
                if proposed != overrides:
                    variants.append((proposed, reasons))
        for changes, reasons in variants:
            options = []
            for key, value in sorted(changes.items()):
                options += ["--set", key + "=" + str(value)]
            result = call(["--profile", name, *games, *options, *files])
            # Freeze generation/layout/boot and every capability except the explicit axes.
            expected = dict(base)
            expected.update(changes)
            if result.get("baseProfile") != name or result.get("overrides") != changes:
                raise ValueError("analyzer did not apply the declared override set")
            if len(result.get("programs", [])) != len(identities):
                raise ValueError("analyzer omitted snapshot inputs")
            effective = result["effectiveProfile"]
            for key in ("name", "generation", "compat", "tagShift", "tagCode", "tagData", "tagHeap",
                        "dynFirst", "dynCount", "heapLimit", "bootCode", "bootData", *AXES):
                if effective[key] != expected[key]:
                    raise ValueError("unrequested profile mutation: " + key)
            repeated_variant = call(["--profile", name, *games, *options, *files])
            if repeated_variant != result:
                raise ValueError("non-deterministic capability replay: " + name)
            replays.append({"baseProfile": name, "overrides": changes, "reason": reasons,
                            "repeatEquivalent": True, "structurallyComplete": structurally_complete(result), "result": result})
    for item in replays:
        result = item["result"]
        item["findingsComplete"] = all(p.get("issueTotal") == len(p.get("issues", [])) for p in result["programs"])
        item["evidenceComplete"] = all(p.get("evidenceTotal") == len(p.get("evidence", [])) for p in result["programs"])
        item["failures"] = [
            {"logicalName": identities[i]["logicalName"], "sampleSha256": identities[i]["sha256"],
             "analyzable": p["analyzable"], "decodeProblems": p["problems"],
             "issues": p["issues"]}
            for i, p in enumerate(result["programs"])
            if not p["analyzable"] or p["problems"] or p["issues"]]
    return {"schema": "openbgi-capability-replay-v1", "core": "openbgi-android/static",
            "analyzerSha256": analyzer_hash, "manifestSha256": manifest_hash,
            "configSha256": config_hash, "requestedLanguage": data.get("requestedLanguage", ""),
            "resolvedLanguage": data.get("resolvedLanguage", ""), "patch": data.get("patch", ""),
            "coverage": data.get("coverage", {}), "inputs": identities, "replays": replays,
            "runtimeVerified": False, "selectionApplied": False,
            "limitations": ["Static replay does not prove startup, scenes, audio or save/load.",
                            "Automatic proposals use independent display and A009 literal SE-slot evidence only; text/sprite require explicit overrides. SE reasons are conditional lower bounds, not original engine capacity or runtime proof.",
                            "All-failed samples remain in the report; combinations cannot change generation or pointer layout.",
                             "Analyzer dependencies and host environment are not copied or hashed; this is not a process sandbox.",
                             "Output uses temporary disk files checked after exit; disk growth before timeout is not quota-limited."]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--analyzer", required=True)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--games")
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument("--profile", action="append", default=[])
    choice.add_argument("--all-profiles", action="store_true")
    parser.add_argument("--set", action="append", default=[])
    parser.add_argument("--propose", action="store_true")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    try:
        report = run_replay(args)
        with Path(args.output).open("x", encoding="utf-8", newline="\n") as out:
            json.dump(report, out, ensure_ascii=False, indent=2, sort_keys=True)
            out.write("\n")
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError) as error:
        parser.exit(1, "replay: " + str(error) + "\n")


if __name__ == "__main__":
    main()
