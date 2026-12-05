# Offline capability replay (P5.3)

`bgireplay` analyzes decoded VM programs without executing them. `profile_replay.py` verifies a bounded snapshot, repeats unchanged profiles, and records explicit or evidence-backed capability proposals. The output is a static candidate report; it never applies game settings.

Build `make tools` using the normal host dependencies, or build just `bin/bgireplay`. Export a private snapshot using the existing resource layers and language aliases:

```sh
sh tools/android/tests/run-profile-snapshot.sh GAME_DIR /tmp/game-snapshot
python3 tools/profile_replay.py --analyzer bin/bgireplay \
  --manifest /tmp/game-snapshot/manifest.json --all-profiles --output /tmp/baseline.json
python3 tools/profile_replay.py --analyzer bin/bgireplay \
  --manifest /tmp/game-snapshot/manifest.json --profile 1.659 --propose --output /tmp/candidates.json
```

The snapshot directory must not exist. It contains decoded game program bytes, and must remain private. Only the JSON replay report is suitable as a diagnostic artifact; review resource names before sharing it. No dialogue or program bytes are included in the report. A failed export may leave an incomplete directory without a manifest; retry with a fresh directory.

The exporter follows the selected archive language, active overlays and logical startup selection. It records SHA-256 of each decoded program and the effective configuration identity. If a configuration was used, replay requires `--games PATH` with matching bytes. The exporter does not copy configuration entries containing local directories. It admits at most 32 programs, 64 acquisition attempts, and a 2 MiB cumulative acquisition/decoded budget, with explicit partial coverage and read failures. It does not claim full-game coverage.

Only five independent axes can be overridden:

```sh
python3 tools/profile_replay.py --analyzer bin/bgireplay \
  --manifest /tmp/game-snapshot/manifest.json --profile 1.659 \
  --set screenModes=16 --set richTextMetrics=0 --set seSlots=128 \
  --output /tmp/explicit.json
```

Allowed values: `screenModes=0|16`, `seSlots=0|128`, and `richTextMetrics`, `textLayoutQueryReversed`, `spriteBitmapQuery` each `0|1`. Duplicate axes and every other field are rejected. Generation, pointer tags/shift/dynamic strategy, heap limit, boot areas and compatibility level remain the base profile's tuple. An explicit display override leaves the other axes untouched, unlike omission while parsing a legacy profile configuration.

Automatic proposals currently cover only `screenModes=16` when retained display evidence has indices beyond the base count. Every reason cites a sample digest, logical name, opcode, program-area offset, mask and low conditional confidence. There is no automatic SE/text/sprite proposal because the current analyzer has no corresponding evidence. Callers can explicitly test these axes, with authority recorded as caller-explicit/unverified.

`--all-profiles` repeats every effective profile without overrides, compares exact reports, and compares each effective profile with the inventory. The report includes analyzer and manifest digests, language/patch identity, every retained input and static finding/evidence. Verified program, configuration and analyzer bytes are retained in a private temporary directory and reconstructed before each invocation, so later changes to original paths cannot silently replace replay input. Dynamic dependencies and host environment are not copied or hashed; the tool is not a process sandbox. Replies use temporary disk files with bounds checked after exit, not an execution-time disk quota. Runtime startup, scenes, audio, text encoding and save/load remain unverified. Host/platform availability findings may differ from an Android build.
