# Verified launch plans

A launch is now a core-specific decision, not a second unrelated reading of launcher settings.

1. Existing resource/data/encoding preparation runs off the VM path.
2. After core choice, the launcher creates a plan on a worker under the game lock. The plan binds the entry, core, resolved profile/encoding/language, decoded boot digest, effective configuration and bounded resource/patch identities.
3. Known Android matches or a unique bounded structural candidate can resolve an automatic profile. Parallel/conflicting/no-evidence candidates stop automatic startup and require an explicit manual choice. The decision does not overwrite the user's profile setting.
4. The engine Activity loads that private plan by UUID+entry ID, takes the existing save/patch locks, recovers data, and verifies the plan off the UI thread. A change causes rejection, not a silent re-probe.
5. JNI receives the three resolved options. Both native routes consume those options rather than re-reading mutable profile/encoding/language settings. The Android engine strictly rejects an unknown automatic boot or invalid forced profile before VM startup; a manual profile never invents Tayutama as the product identity.

Upstream 1.1 does not yet expose an independently verifiable automatic decision to this planner, and its own unknown path can retain a default profile. Therefore upstream `auto` is explicitly unavailable in verified plans for now: choose a supported manual upstream profile. Android candidates are never copied over as upstream analysis authority. This is a deliberate safety restriction, not a claim that upstream detection is implemented here.

## Translation and language safety

Recognized CPK+key or EVB containers require a completed import report bound to the current shallow package identity. Old reports without that binding must be refreshed by processing the patch again. Embedded EXE EVB candidates are checked with the existing bounded static parser; executable code is never loaded. An unsupported paired key blocks a translated launch instead of silently showing the original game. To play an original distribution without preparing the patch, select a separate original resource directory.

A selected language resource ID must still exist. Missing `cn/tc/en` cannot silently resolve to the default or another language. Encoding readiness/manual choices are preserved; the plan records the actual resolved resource view.

## Scope and limitations

The plan is private local consistency state, not a cryptographic authorization signature. Boot/configuration and import report content are digested; most large assets and package payloads use metadata and bounded headers rather than whole-game hashes. Cooperative writes are locked; non-cooperating external modification between verification and native mounting remains outside atomic-snapshot guarantees. Native mounts still use the existing storage layer.

Automatic resolution is bounded sampling, not the user-requested full 128 MiB audit. It does not prove runtime compatibility. A valid manual selection is an explicit experiment; unknown product identity is left empty unless a known product match or explicit native product argument establishes it.

Activity recreation, background/foreground transitions and two-process lock handoff need device integration testing. Existing VM sessions are brought to front rather than creating another plan/core choice. No device installation is part of the host implementation validation.
