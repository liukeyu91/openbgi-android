#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Linux host, JDK and desktop OpenBGI build dependencies. Pass unpacked game directories.
set -eu
[ "$#" -gt 0 ] || { echo "usage: $0 GAME_DIR ..." >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT HUP INT TERM
export JAVA_HOME=${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}
# The Android JNI file also exports a glyph query which the desktop backend lacks.
cat > "$out/bridge.c" <<'C'
#include <stdint.h>
int OsPosix_MissingGlyphs(const char* family, uint32_t* points, int count) { return -1; }
#include "compat_jni.c"
C
make -C "$root" -f Makefile -f - OBJ_DIR="$out/obj" BIN_DIR="$out" \
    OPT="-O2 -fPIC -D_GNU_SOURCE" "$out/libopenbgi.so" <<'MAKE'
$(BIN_DIR)/libopenbgi.so: $(LIB_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) -Isrc/os/android -I"$(JAVA_HOME)/include" -I"$(JAVA_HOME)/include/linux" -shared -o $@ $(BIN_DIR)/bridge.c $(LIB_OBJ) $(LDLIBS)
MAKE
(
    cd "$root/tools/android"
    sh generate-profiles.sh "$out/EngineProfiles.java"
    javac -encoding UTF-8 -d "$out" "$out/EngineProfiles.java" tests/ProfileBlindTest.java \
        NativeProgramInspector.java ProgramCompatibility.java CompatibilityCache.java ResourceInventory.java ArchiveTextSamples.java ArchiveLanguage.java \
        GamePatch.java GameImport.java GameSettings.java GameTextCodec.java EncodingDetector.java Blob.java \
        DiscImage.java ContainerGame.java ResourceLayers.java DirectGame.java SaveBackup.java SaveRestore.java PatchDoctor.java
)
java -Djava.library.path="$out" -cp "$out" org.openbgi.port.ProfileBlindTest "$@"
