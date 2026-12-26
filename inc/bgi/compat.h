/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_COMPAT_H_
#define BGI_COMPAT_H_
#include "bgi/common.h"

#define COMPAT_MAX_ISSUES 64
#define COMPAT_MAX_EVIDENCE 128
#define COMPAT_EVIDENCE_MAGIC 0x50354556u
#define COMPAT_EVIDENCE_VERSION 2u
/* All offsets are relative to the unpacked DisMap.area, not the file header. */
typedef struct CompatEvidence {
	uint32_t kind, opcode, offset, value, aux, confidence;
	/* kind 1: display mask / mode count, confidence 1 (conditional).
	 * kind 2: valid tagged code read / byte width, confidence 2 (static).
	 * kind 3: out-of-range tagged code read / byte width, confidence 1.
	 * kind 4 (offline only): A009 literal SE slot / active slot count, confidence 1. */
} CompatEvidence_t;
#define COMPAT_MAX_PROGRAM (8u * 1024u * 1024u)
typedef struct CompatIssue {
	uint32_t opcode, offset;
	int kind; /* 1: unimplemented; 2: undefined in profile; 3: unavailable on host; 4: possible display mode mismatch; 5: possible SE slot mismatch (offline only) */
} CompatIssue_t;
typedef struct CompatResult {
	uint32_t instructions, problems, total, codeReads;
	int count;
	CompatIssue_t issues[COMPAT_MAX_ISSUES];
	uint32_t evidenceTotal, evidenceCount;
	CompatEvidence_t evidence[COMPAT_MAX_EVIDENCE];
} CompatResult_t;

/* Read-only configuration in a process which does not run the VM. The caller
 * serializes a configure/check session. No engine initialization or execution. */
const char* Compat_Configure(const char* gamesJson, const char* profile, const uint8_t* boot, uint32_t size);
int Compat_CheckProgram(const uint8_t* file, uint32_t size, CompatResult_t* result);
/* A product must be a literal compared with the same local buffer filled by
 * 80 E8, followed by a conditional branch. Only ASCII option-safe IDs. */
int Compat_BootProduct(const uint8_t* file, uint32_t size, char* out, size_t capacity);
/* Returns zero without a reliable literal, -1 for insufficient slots, +1 for
 * enough slots. Used only to rank otherwise viable startup profiles. */
int Compat_SlotFit(const uint8_t* file, uint32_t size);
/* Extended evidence stays outside the Android JNI v2 report. */
int Compat_CheckProgramOffline(const uint8_t* file, uint32_t size, CompatResult_t* result);
#endif
