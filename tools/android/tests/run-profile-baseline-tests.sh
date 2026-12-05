#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host-only P5.0 baseline; no game resources or device are required.
# Usage: CC=... EXTRA_CFLAGS=... sh tools/android/tests/run-profile-baseline-tests.sh OUTPUT_DIR
set -eu
[ "$#" -eq 1 ] || { echo "usage: $0 OUTPUT_DIR" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
mkdir -p "$1"
output=$(CDPATH= cd -- "$1" && pwd)
work=$(mktemp -d /tmp/openbgi-p5-baseline.XXXXXX)
echo "P5.0 scratch: $work"
echo "P5.0 output: $output"
# Keep scratch/build logs on failure as well as success for diagnosis.
make -C "$root" -j6 OBJ_DIR="$work/obj" BIN_DIR="$work/bin" \
    OPT="-O1 -fPIC -D_GNU_SOURCE" \
    "$work/bin/test_profiles" "$work/bin/test_games" \
    "$work/bin/test_compat" "$work/bin/test_vm" "$work/bin/test_profile_caps" >"$output/build.log" 2>&1 || {
    echo "P5.0 build failed; see $output/build.log" >&2
    exit 1
}
for target in profiles games compat vm profile_caps; do
    (cd "$work" && BGI_TEST_TMP="$work" "$work/bin/test_$target") \
        >"$output/$target.log" 2>&1 || {
        echo "P5.0 test_$target failed; see $output/$target.log" >&2
        exit 1
    }
    echo "PASS test_$target"
done
(cd "$work" && BGI_TEST_TMP="$work" "$work/bin/test_profiles" --dump) \
    >"$output/profiles.tsv" 2>"$output/dump.log"
(cd "$work" && BGI_TEST_TMP="$work" "$work/bin/test_profiles" --dump) \
    >"$work/profiles-repeat.tsv" 2>"$output/dump-repeat.log"
cmp "$output/profiles.tsv" "$work/profiles-repeat.tsv"
# Snapshot the generated automatic candidates separately from the native effective table.
sh "$root/tools/android/generate-profiles.sh" "$output/EngineProfiles.java"
# Record input identities without including user paths or game data in the baseline.
(cd "$root" && sha256sum tests/profiles.c tests/profile_caps.c inc/bgi/version.h src/core/version.c src/sys/display.c \
    src/vm/opset.c src/vm/ops_gfx2.c src/gfx/sprite.c src/gfx/dispobj.c \
    src/vm/checks.c src/snd/wm/wavemaster.c \
    tools/android/generate-profiles.sh tools/android/tests/run-profile-baseline-tests.sh) \
    >"$output/sources.sha256"
(cd "$output" && sha256sum profiles.tsv EngineProfiles.java) >"$output/baseline.sha256"
echo "PASS repeated effective profile export (byte identical)"
