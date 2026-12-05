# Compatibility matrix and diagnostic export (P5.5)

A matrix row represents one edition × language-resource set × patch × core. Static observations and runtime stages have separate fields. Title, body, key scene, existing-save write/read, new-save write/read, and completion remain pending until evidence for that exact input/core exists.

`tools/compatibility_matrix.py` imports offline capability-replay reports and preserves input/analyzer/report digests, profile overrides, coverage and failure opcode/offsets. It creates an Android host-static row and an upstream row with no same-input runtime evidence. It never transfers Android results to upstream or promotes a static pass into runtime success. The script-fixture edition labels identify system-script subsets, not authenticated complete distributions.

```sh
python3 tools/compatibility_matrix.py \
  --replay EDITION CN /tmp/cn-replay.json \
  --replay EDITION TC /tmp/tc-replay.json \
  --output /tmp/matrix.json --markdown /tmp/matrix.md
```

Each output path must be new. The JSON is the detailed record; Markdown is a compact view. `failure` remains null when there is no observed runtime failure. Static failures retain sample identity and available compatibility-issue locations in each replay. Decode failures currently retain a count and sample identity; their precise failure offsets are not yet exposed. Completion is never inferred from script coverage. An issue count of zero does not erase decode problems; both contribute to the static status.

The Android compatibility dialog offers a user-initiated diagnostic export through the system document picker. The ZIP contains only `manifest.json` and `compatibility.json`, generated from a strict whitelist. It includes static core/build/profile status, numeric counts, bounded evidence hashes and numeric opcode/offset/operand fields. Script names are replaced with digest-based aliases. Only built-in profile identifiers are retained; custom names are redacted.

The export excludes source paths, personal directory names, rendered free-text reports/errors, dialogue, saves, raw scripts, game resources, crash logs, cache file paths and unrestricted diagnostic strings. It does not reuse the broader crash-log export. Unsupported build/profile identifiers are redacted. Other locale resources fall back to the default text where untranslated.

Export does not change settings, apply candidates, start the game, or send a report anywhere. The user selects the output destination. Android UI/device invocation still requires device testing; host tests validate the archive contents and redaction rules.
