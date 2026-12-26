# Compatibility adaptation and postmortem workflow

The purpose of accepting a new edition is to grow verified compatibility, not just collect another product-name exception. Keep the private game assets and the portable technical evidence separate.

## 1. Bind the sample before testing

- Record original PE version, compatibility number, product check, original and patch carrier hashes, archive language and patch manifest. Preserve original assets. A version label, distribution name, or same executable filename is not enough to identify an edition.
- Assign independent lanes: (A) engine identification, opcode/operand evidence and capability classification; (B) patch format, encoding, resource identity and import integrity; (C) runtime reproduction and regression. Reuse existing bounded snapshots and known-good binaries instead of rebuilding all cores at the start. The coordinator checks that the lanes used the same input identity and reviews diffs and test outcomes before building a package.
- Hash and keep original vs translated bootstrap scripts distinct. A modified BP length, dispatch behavior, or asset layout may identify the translation adapter rather than the original engine generation. For translation carriers, compare independent extraction results when practical; exclude executable code and saves.

## 2. Diagnose precedences, not just failures

Keep separate fields for the PE engine version, static dialect candidate, required/observed capabilities, per-core named profile and runtime-verified fallback. A fallback that reaches the title is not an exact version match or proof that every opcode has the same semantics.

Compare candidates in the same core and with the same sample. Record the first observed fault with the program and instruction offsets, exact opcode and operand class; classify unknown opcode, unsupported semantic behavior, insufficient capacity, invalid resource or encoding separately. Preserve negative controls and neighboring profiles. A valid feature proposal must cite concrete opcode/operand evidence and its confidence; replay it without mutating other profile axes. For a genuinely unknown operand, retain the uncertainty rather than selecting a wider capability table on every game.

FD Vol.01 (PE 1.647) illustrated this separation: automatic 1.636 failed at `$9109`; 1.653 failed at `$910A`; 1.659 reached `$A009` with an out-of-range SE slot; the existing 1.659.8 fallback has the extended capacity. That is proof of a tested compatibility combination for that edition, **not** proof of a universal equivalent 1.647 dialect. The same case also exposed an EVB bootstrap size discrepancy and the need for GBK; those are translation-layer evidence, not generation evidence.

## 3. Establish what actually ran

Use [offline capability replay](profile-replay.md) and [the compatibility matrix](compatibility-matrix.md) for static evidence. When using a headless host, do not classify an exit code of zero as a successful game run. A VM script error can produce a zero exit code. A quiet early exit can produce zero screenshots without a reported VM error. A screenshot is evidence only after its relevant stage is actually checked.

The local auditing tool records the bounded log and capture digests, explicit VM error coordinates, exit code, and frame counts without exposing raw script/dialogue or local paths in the report:

```sh
python3 tools/runtime_replay_audit.py \
  --case candidate-a /private/candidate-a \
  --case candidate-b /private/candidate-b \
  --output /private/runtime-audit.json
```

`vm-error` and `process-error` are failure findings even if other evidence exists. `no-frame-evidence`, `incomplete`, and `capture-mismatch` must not be treated as passes. `time-limit-with-frame-evidence` and `ended-with-frame-evidence` are only observed frame evidence, never a gameplay-stage pass. The audit assumes the standard headless run layout `run.log`, `end.code`, numbered PNG files, and optional `targets.txt`. It is not an image decoder or screenshot content classifier; the caller must separately check the actual title, readable text, scene, and restored save state. It does not accept interactive/window-host results as if they were headless results.

For each core and resource layer, keep explicit criteria for title, body, next scene, save *and* load to a previously observed state, options, audio and device. Record the exact input/binary/configuration and checkpoint evidence; do not promote a static/analyzer result into runtime success or transfer the other core's pass to this one. The source fixture's validation stage does not extend to all routes.

## 4. Close the loop

- Every fault should yield one of: a tested reusable fix; a bounded evidence rule; an edition-specific fallback with precise scope; or an explicit unresolved blocker. Add positive and negative synthetic tests before widening the shared logic; repeat the original failing sample and a known-good control when feasible.
- Separate boot/first-dialogue smoke tests from later save/audio/device checks. Use explicit inputs and checkpoints to avoid repeatedly replaying the title when a reliable later initial state can be reused; do not import a user's personal save for testing without need.
- Build/sign the local dual-core test package only when both cores' actual new artifacts and the patch-profile entry have been verified. Check package ID, prior test certificate, ARM64 ELF contents, DEX profile, alignment and checksum; build success or an unchanged APK filename alone is not an adequate gate.
- Publish no game assets, personal logs, save data, or full translated scripts. Keep diagnostics whitelisted. Keep incomplete checks and limits explicit; no claim of support for a whole engine version from one game's opening. For next samples, prefer a different vendor, next-neighbor engine build, or different patch/encoding mechanism to reduce uncertainty rather than repeating identical products.
