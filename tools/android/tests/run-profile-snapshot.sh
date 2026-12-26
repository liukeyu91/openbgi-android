#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Linux host and JDK only; no JNI or C build. Snapshot bytes are private temporary test resources.
set -eu
[ "$#" -eq 2 ] || { echo "usage: $0 GAME_DIR OUTPUT_DIR" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT HUP INT TERM
(
    cd "$root/tools/android"
    sh generate-profiles.sh "$out/EngineProfiles.java"
    javac -encoding UTF-8 -d "$out" "$out/EngineProfiles.java" tests/ProfileSnapshot.java \
        ProgramCompatibility.java CompatibilityCache.java ResourceInventory.java ArchiveTextSamples.java ArchiveLanguage.java \
        GamePatch.java GameImport.java GameSettings.java GameTextCodec.java EncodingDetector.java Blob.java \
        DiscImage.java ContainerGame.java ResourceLayers.java DirectGame.java SaveBackup.java SaveRestore.java PatchDoctor.java
)
java -cp "$out" org.openbgi.port.ProfileSnapshot "$@"
