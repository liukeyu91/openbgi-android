# P5.0 effective profile baseline

This baseline observes the Android source core through its host build. It does not change profile selection, configuration parsing, or runtime behavior. The native test is included by the existing `tests/*.c` Makefile rule.

Run from the source root with the usual host compiler and dependencies:

```sh
sh tools/android/tests/run-profile-baseline-tests.sh /tmp/openbgi-p5-results
```

The script retains isolated build objects in a reported temporary directory. `profiles.tsv` records the built-in table followed by the effective table after loading synthetic configuration. It regenerates that export in a second process and requires byte equality. `EngineProfiles.java` is the generated Java automatic candidate list; it is recorded separately because custom native profiles are not automatically added to it. Source and output SHA-256 manifests bind the baseline to the tested files. Build and individual test logs are retained in the chosen output directory.

Use `test_profiles` without arguments for assertions and `test_profiles --dump` for the TSV. The test writes synthetic configuration only in `BGI_TEST_TMP` (or its working directory), then removes its scratch configuration. No game archives, dialogue, save data, or personal resource paths are collected.

## What the observations mean

- Profile fields are obtained from `Engine_ProfileAt`, not reconstructed from generation names. `Engine_ProfileOfGen` supplies only the immutable generation base used by configuration parsing.
- Display widths/heights come from `Display_InitSizeTable`; the logical count comes from `Display_ModeCount`. All 16 storage entries are retained, including entries outside the logical range. In particular, 1.69 has four logical modes even though its initialized array contains seven nonzero entries.
- The setter's accepted range is recorded independently of the opcode's availability. `Display_SetSizeEntry` accepts eight slots for ordinary profiles, including early profiles whose logical mode count is four. Whether `$8160` exists is recorded from the opcode set.
- `seSlots` stores 0 or 128 after parsing; `Wm_SeSlotCount` resolves 0 to 64. This phase records capacity, not sound playback or stop behavior.
- `$929C`, `$929B`, and `$9138/0x10` columns describe the inspected source branches. They are explicitly marked `source-derived`; this phase does not claim VM execution coverage for those contracts.

## Configuration rules established by the source

`Engine_LoadGamesJson` first installs a usable external profile list, then `MergeDefaults` appends missing built-in names. Thus a small list is not the entire final effective table. Existing names override their built-in counterparts and remain in file order; missing built-ins follow in built-in order. `Engine_ProfileOfGen` remains unchanged.

Omitted fields inherit the selected generation's built-in profile, not a same-named special profile. In particular, `1.659.8` is a profile name but not a generation name: it needs `generation: "1.659"` in external configuration. If that entry omits `screenModes` and `seSlots`, it receives ordinary 1.659 values. An entry with an unknown generation is skipped; default merging may then restore the built-in name. Unsupported `screenModes` normalizes to 0; every `seSlots` other than 128 normalizes to 0.

These observations intentionally preserve current behavior. Any future parser or capability changes must update the baseline with an explanation rather than silently changing these contracts.

## P5.1 independent contracts

The Android profile now has three independent numeric switches (JSON booleans are also accepted):

| Field | 0 | 1 |
|---|---|---|
| `richTextMetrics` | `$929C` returns line count | returns saved metrics handle consumed by `$9294` |
| `textLayoutQueryReversed` | `$929B` takes `no, out` | takes `out, no` |
| `spriteBitmapQuery` | `$9138/0x10` delegates to base query | returns sprite bitmap ID |

Omitted switches inherit **normalized** `screenModes == 16`, retaining every legacy custom profile's behavior. Explicit 0 overrides that inheritance. Values other than exact 0/1 (including fractions), or values of unsupported JSON types, use the same inherited fallback. Serialization writes the resolved switches so independent combinations survive reload. The generation base and pointer layout are unchanged.

`screenModes` controls only display count/table/setter; the three consumers above use their own switches. `seSlots` controls audio capacity and VM slot validation now calls `Wm_SeSlotCount`, sharing the mixer implementation's effective bound.

The legacy TSV format stays unchanged for byte comparison with the P5.0 artifact, but its semantic columns now derive from the independent fields. Configuration assertions additionally cover display-only, SE-only, metrics-only, query-only, sprite-only and invalid/boolean values, with all fields checked after serialization. `test_profile_caps` exercises actual consumers with independent profile combinations; its log and the P5.1 result record state execution coverage and remaining device verification.

Dual-core mapping, actual device startup, encodings, game scenes, and save/load remain separate verification tasks.
