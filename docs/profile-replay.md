# Offline capability replay (P5.3)

## Android runtime

Game settings → OpenBGI Android → Advanced exposes the same five axes as `bgireplay`. Both use `Engine_ApplyCapabilities`. Each axis inherits the selected profile until changed. Overrides apply to the current session after profile selection and before display and VM initialization. The static compatibility report still describes the base profile.

The optional display probe checks up to 32 startup samples. A decoded `$8060` mismatch must have matching evidence at the same offset for a mode in 8–15. The engine process rechecks the sample digest. Only generations from 1.659 with the standard eight-mode table can automatically extend it. Conditional evidence can include a branch the game never takes.

## Host tool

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

Automatic host-only proposals independently replay `screenModes=16` for out-of-table display evidence and `seSlots=128` for a statically known `$A009` sound-effect slot in 64–127 against a 64-slot table. `$A009` consumes `slot, volume` (volume on top, validated first); the bounded probe follows literals, a tracked local and non-negative, non-overflowing constant addition, never unknown/dynamic slot values. An unknown volume leaves the finding conditional; a known invalid volume suppresses the finding. A slot of 128 or above is not repairable by the 128-slot candidate. Every reason carries a sample digest, logical name, opcode, program-area offset and low conditional confidence. An SE reason records the observed slot and `minimumSlotCount=slot+1`, not the original game engine's capacity; 128 is only an existing profile capability candidate. The offline replay exposes new evidence kind 4 (slot / active count) and issue kind 5 (possible SE slot mismatch), without changing the Android JNI v2 protocol, static ranking or automatic on-device configuration. No runtime execution or automatic configuration follows from a proposal. Callers can explicitly test text/sprite axes, with authority recorded as caller-explicit/unverified.

`--all-profiles` repeats every effective profile without overrides, compares exact reports, and compares each effective profile with the inventory. The report includes analyzer and manifest digests, language/patch identity, every retained input and static finding/evidence. Verified program, configuration and analyzer bytes are retained in a private temporary directory and reconstructed before each invocation, so later changes to original paths cannot silently replace replay input. Dynamic dependencies and host environment are not copied or hashed; the tool is not a process sandbox. Replies use temporary disk files with bounds checked after exit, not an execution-time disk quota. Runtime startup, scenes, audio, text encoding and save/load remain unverified. Host/platform availability findings may differ from an Android build.
