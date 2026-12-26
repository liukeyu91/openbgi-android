# Verified launch plans

The library resolves one plan for the selected core. The engine process verifies that decision before starting the VM.

1. `LauncherActivity` resumes an existing game if one is running. For a new session it prepares the resources and encoding, then asks the player to choose a core.
2. Under the game lock, `LaunchPlan.prepare` compares snapshots taken before and after profile selection. Each snapshot uses `ResourceInventory` to collect the program digest and resource metadata in one directory walk. The compatibility cache uses just the program digest and its own sampled byte ranges.
3. `LaunchPlanFile.publish` writes a private temporary file and atomically renames it. The worker releases the lock before the launcher sends the UUID and entry ID to `GameActivity`. Cancelling the launch discards the file. Activity recreation can reread it with the same token.
4. In the engine process, `PreparedLaunch` acquires the save and patch locks, recovers data and prepares translation settings. `LaunchPlan.verify` checks the recorded decision against a fresh snapshot. Changed inputs require a new plan. The worker transfers the locks to the Activity on success.
5. JNI receives the resolved profile, encoding, archive language and any product ID derived from the boot script. Android also receives its capability overrides and display mask. Session choices stay in memory and leave the saved preferences intact.

## Profile selection

Both cores use the launcher's static analysis for automatic selection. A known game match selects `game-match`. A unique script candidate selects `script-probe`. When candidates tie after complete sampling without protocol or read errors, `compatible-base` picks the first ranked candidate. This provides a starting profile without identifying an exact engine version. Unresolved choices require a manual profile.

For an unlisted game, the analyzer reads a product ID only from a decoded sequence that gets the product name into a local buffer, compares that same buffer with a literal, then branches. Different matching literals cancel the result. The v3 launch plan includes this ID in its decision digest and rechecks it against the current script before passing it to either core. Existing table entries keep their own product names.

With this evidence, a shortened translated program can contribute to ranking when its only structural diagnostic is the old size in its header. The analyzer uses only the bytes present. Literal sound effect slots in `environ._bp` can distinguish otherwise compatible profiles. When 1.659 lacks the required slots, its 128-slot variant 1.659.8 takes priority over a change of pointer layout. This can resolve a tie even when an additional module fails to decode under every candidate, provided the boot script decodes and the preferred candidate has no missing handlers or display conflicts. The full scan still reports incomplete coverage.

For a manual choice, the launcher checks Android profiles against the selected game table. Upstream 1.1 validates its built-in profile in its own native host. Android capability overrides and display probing are disabled for upstream.

Run `sh tools/android/tests/run-compatibility-tests.sh` from the repository root to exercise selection, plan file handoff, resource changes and patch bindings with synthetic inputs.

## Translation and language safety

Recognized CPK+key or EVB containers require a completed import report bound to the current shallow package identity. Old reports without that binding must be refreshed by processing the patch again. Embedded EXE EVB candidates are checked with the existing bounded static parser; executable code is never loaded. An unsupported paired key blocks a translated launch instead of silently showing the original game. To play an original distribution without preparing the patch, select a separate original resource directory.

A selected language resource ID must still exist. Missing `cn/tc/en` cannot silently resolve to the default or another language. Encoding readiness/manual choices are preserved; the plan records the actual resolved resource view.

## Scope and limitations

The plan is private local consistency state, not a cryptographic authorization signature. Boot/configuration and import report content are digested; most large assets and package payloads use metadata and bounded headers rather than whole-game hashes. Cooperative writes are locked; non-cooperating external modification between verification and native mounting remains outside atomic-snapshot guarantees. Native mounts still use the existing storage layer.

Automatic resolution uses bounded sampling. A separate compatibility scan has a 128 MiB budget. It does not prove runtime compatibility. A valid manual selection is an explicit experiment; unknown product identity is left empty unless a known product match or explicit native product argument establishes it.

Activity recreation, background/foreground transitions and two-process lock handoff need device integration testing. Existing VM sessions are brought to front rather than creating another plan/core choice. No device installation is part of the host implementation validation.
