# Cross-core capability mapping (P5.4)

`tools/profile_core_map.py` compares captured effective profile values from the Android source core's `bgireplay --profiles` and the local upstream 1.1 host probe. It reports each side's values and their authority without changing either core's selection.

The matching key is a profile name only within a captured inventory. The report also compares the full generation, compatibility, pointer-layout and boot-capacity tuple; shared names never override a mismatch. Duplicate names fail as ambiguous, absent names remain unavailable, and equal fields do not imply identical runtime behavior.

| Capability | Android source core | Upstream 1.1 |
|---|---|---|
| Display table and logical count | `screenModes`, generation defaults | `Engine_HasExtendedTables` plus generation |
| SE capacity | independent `seSlots` | same extended-tables helper as display |
| Rich text return | independent `richTextMetrics` | line count in current source |
| Layout query operand order | independent `textLayoutQueryReversed` | `no,out` in current source |
| Sprite bitmap parameter | independent `spriteBitmapQuery` | delegates to base in current source |
| `$8139` archive-name return | preserve current Android implementation | ordinary / exact 1.659.8 / 1.680 have separate return contracts |

Upstream `Engine_IsFullHD` requires generation 1.659 and the exact name `1.659.8`. Renaming a copy of that profile therefore changes its display/SE effective values despite an unchanged layout tuple. The probe includes this synthetic case. This is recorded as a name dependency, not an independent mapping.

`OpenBGI_ProfileName(int)` enumerates upstream built-in supported profile names. It does not report an instance's selected profile or enumerate its external configuration. The probe separately checks the effective `Engine_ProfileAt(instance,index)` and selected `instance->engine.profile`.

Both cores use the Android analyzer to select a built-in profile for the session. A known match or a manual selection takes precedence. Otherwise, the probe compares up to 32 scripts, prioritizing display compatibility, valid code reads and fewer unimplemented instructions. A complete tie uses built-in order and retains the candidates as `TIED`; `compatible-base` records a fallback, not an exact engine identification. Conflicting or inconclusive evidence still requires a manual choice.

The upstream bridge checks the selected name against `OpenBGI_ProfileName` before passing `--engine` to the host. Android capability overrides stay local to the Android core.

OpenBGI Android supports independent overrides in [offline replay and per-game settings](profile-replay.md). OpenBGI 1.1 uses named profiles only and ignores Android overrides.

Display/SE tables and setter bounds are host-executed observations. Text, sprite and archive return contracts in the upstream inventory are explicitly source-derived. Device title/body/scene/save/load and CP932/CP950 remain pending per core. The existing Android UI's compatibility scan is sourced from the Android analyzer even when the user later starts upstream.
