/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/compat.h"
#include "bgi/asm.h"
#include "bgi/display.h"
#include "bgi/version.h"
#include "bgi/vm.h"
#include "bgi/snd/wavemaster.h"

const char* Compat_Configure(const char* gamesJson, const char* profile, const uint8_t* boot, uint32_t size)
{
	Engine_ResetGames();
	if(gamesJson && *gamesJson && !Engine_LoadGamesJson(gamesJson))
		return NULL;
	if(profile && strcmp(profile, "auto"))
	{
		if(!Engine_SelectProfile(profile)) return NULL;
	}
	else if(!boot || !size || !Engine_DetectGame(boot, size))
		return NULL;
	Vm_TablesInit();
	return gEngine->name;
}

static uint32_t Read32(const uint8_t* p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Track only the top three operands and the last full-width local store.
 * Unknown operations and control-flow joins discard the whole window. */
typedef struct ProbeValue
{
	unsigned modes;
	uint32_t address;
	int local, literal, modesKnown, seLiteral;
} ProbeValue;
typedef struct Probe
{
	ProbeValue top, second, third, saved;
	uint32_t slot;
	int stored;
} Probe;

static void RecordEvidence(CompatResult_t* result, const AsmInsn_t* in, uint32_t off,
	uint32_t kind, uint32_t value, uint32_t aux, uint32_t confidence)
{
	/* At most one record per decoded instruction, bounded by MAX_PROGRAM. */
	++result->evidenceTotal;
	if(result->evidenceCount < COMPAT_MAX_EVIDENCE)
	{
		CompatEvidence_t* e = &result->evidence[result->evidenceCount++];
		e->kind = kind;
		e->opcode = (uint32_t)(in->fam << 8) | (uint32_t)in->op;
		e->offset = off;
		e->value = value;
		e->aux = aux;
		e->confidence = confidence;
	}
}

static int ProbeInstruction(Probe* p, const AsmInsn_t* in, uint32_t off, uint32_t size, CompatResult_t* result, int offline)
{
	ProbeValue v = {0};
	if(in->fam == 0x80 && in->op == 0x60)
	{
		unsigned modes = p->third.modes;
		uint32_t modeCount = (uint32_t)Display_ModeCount();
		if(p->third.modesKnown)
			RecordEvidence(result, in, off, 1, modes, modeCount, 1);
		memset(p, 0, sizeof *p);
		return modeCount < 32 && (modes >> modeCount) != 0 ? 4 : 0;
	}
	if(offline && in->fam == 0xa0 && in->op == 9)
	{
		/* A009: slot, vol. The volume (top) is validated first; an
		 * unknown volume makes the finding conditional, not proof. */
		uint32_t slots = (uint32_t)Wm_SeSlotCount();
		int known = p->second.seLiteral && p->second.address <= INT32_MAX &&
			(!p->top.seLiteral || p->top.address <= 128);
		int mismatch = known && p->second.address >= slots;
		if(known)
			RecordEvidence(result, in, off, 4, p->second.address, slots, 1);
		memset(p, 0, sizeof *p);
		return mismatch ? 5 : 0;
	}
	if(in->fam)
		goto unknown;
	switch(in->op)
	{
		case 0:
		case 1:
		case 2:
			v.address = (uint32_t)in->v[0];
			v.literal = 1;
			v.seLiteral = offline;
			if(v.address < 16)
			{
				v.modes = 1u << v.address;
				v.modesKnown = 1;
			}
			break;
		case 4:
			v.local = 1;
			v.address = (uint32_t)in->v[0];
			break;
		case 8:
			if(p->top.literal && in->v[0] >= 0 && in->v[0] <= 2 &&
				gEngine->tagShift > 0 && gEngine->tagShift < 32 &&
				(p->top.address >> gEngine->tagShift) == gEngine->tagCode)
			{
				uint32_t offset = p->top.address & ((1u << gEngine->tagShift) - 1u);
				uint32_t width = 1u << (unsigned)in->v[0];
				int valid = offset < size && width <= size - offset;
				RecordEvidence(result, in, off, valid ? 2 : 3, p->top.address, width, valid ? 2 : 1);
				if(valid) ++result->codeReads;
			}
			if(p->top.local && p->stored && p->top.address == p->slot && in->v[0] == 2)
				v = p->saved;
			p->top = v;
			return 0;
		case 0x0a:
			if(!p->top.local || in->v[0] != 2)
				goto unknown;
			p->slot = p->top.address;
			p->saved = p->second;
			p->stored = 1;
			p->top = p->third;
			p->second = p->third = v;
			return 0;
		case 0x20:
			/* Only the offline sound probe follows a non-negative, non-
			 * overflowing constant sum. This is deliberately narrower
			 * than the VM's uint32 wraparound arithmetic. */
			if(!offline || !p->top.seLiteral || !p->second.seLiteral ||
				p->second.address > INT32_MAX || p->top.address > INT32_MAX - p->second.address)
				goto unknown;
			v.address = p->top.address + p->second.address;
			v.seLiteral = 1;
			p->top = v;
			p->second = p->third;
			p->third = (ProbeValue){0};
			return 0;
		case 0x40:
			v.modes = p->top.modes | p->second.modes;
			v.modesKnown = p->top.modesKnown && p->second.modesKnown;
			if(p->third.literal)
				v = p->third.address ? p->second : p->top;
			p->top = (ProbeValue){0};
			p->second = p->third = p->top;
			p->top = v;
			return 0;
		default:
		unknown:
			memset(p, 0, sizeof *p);
			return 0;
	}
	p->third = p->second;
	p->second = p->top;
	p->top = v;
	return 0;
}

static int CheckProgram(const uint8_t* file, uint32_t size, CompatResult_t* result, int offline)
{
	static const struct { int family; VmHandler_t* table; } tables[] = {
		{0,vm_optable_main},{0x7f,vm_optable_7F},{0x80,vm_optable_80},{0x81,vm_optable_81},
		{0x90,vm_optable_90},{0x91,vm_optable_91},{0x92,vm_optable_92},{0xa0,vm_optable_A0},
		{0xb0,vm_optable_B0},{0xc0,vm_optable_C0},{0xd0,vm_optable_D0},{0xe0,vm_optable_E0},{0xef,vm_optable_EF}
	};
	uint8_t seen[BGI_COUNTOF(tables)][256] = {{0}};
	DisMap_t map;
	Probe probe = {0};
	uint32_t off;
	memset(result,0,sizeof *result);
	/* Bound the declared extent too. Shortened translation files may retain
	 * their original size: analyze the available bytes and report the header
	 * discrepancy through Dis_Analyze instead of skipping the whole module. */
	if(!file || size < 16 || size > COMPAT_MAX_PROGRAM || Read32(file) != 16 ||
		size == 16 || !Read32(file+4) || Read32(file+4) > COMPAT_MAX_PROGRAM)
		return 0;
	if(!Dis_Analyze(file,size,gEngine->gen,NULL,&map))return 0;
	result->problems = (uint32_t)map.problems;
	for(off=0;off<map.size;)
	{
		AsmInsn_t in;
		size_t i;
		if(map.kind[off] != DIS_K_CODE)
		{
			if(offline) memset(&probe,0,sizeof probe);
			++off;
			continue;
		}
		if(!off || map.kind[off-1]==DIS_K_DATA || (map.label[off] & (DIS_L_CALL|DIS_L_JUMP|DIS_L_DEAD)))
			memset(&probe,0,sizeof probe);
		if(!Asm_Decode(map.area,map.size,off,gEngine->gen,&in)) { memset(&probe,0,sizeof probe); ++result->problems; ++off; continue; }
		++result->instructions;
		int conditionalIssue = ProbeInstruction(&probe,&in,off,map.size,result,offline);
		for(i=0;i<BGI_COUNTOF(tables);++i)if(tables[i].family == in.fam)
		{
			VmHandler_t handler=tables[i].table[in.op];
			// The active VM table includes overrides and cross-build handlers.
			int kind = !handler ? 2 : handler == Opcode_NotImplemented ? 1 : 0;
#if defined(BGI_ANDROID) || defined(BGI_WASM)
			/* A working VM failure branch does not make external Windows
			 * programs available on Android or in a browser. */
			if(!kind && in.fam == 0x81 && in.op == 0xe0) kind = 3;
#endif
			if(!kind)kind=conditionalIssue;
			if(kind && !seen[i][in.op])
			{
				seen[i][in.op]=1; ++result->total;
				if(result->count < COMPAT_MAX_ISSUES)
				{
					CompatIssue_t* issue=&result->issues[result->count++];
					issue->opcode=(uint32_t)(in.fam << 8) | (uint32_t)in.op;
					issue->offset=off;
					issue->kind=kind;
				}
			}
			break;
		}
		off += in.len;
	}
	Dis_FreeMap(&map);
	return 1;
}

int Compat_CheckProgram(const uint8_t* file, uint32_t size, CompatResult_t* result)
{
	return CheckProgram(file, size, result, 0);
}

int Compat_CheckProgramOffline(const uint8_t* file, uint32_t size, CompatResult_t* result)
{
	return CheckProgram(file, size, result, 1);
}

static int ReadOp(const DisMap_t* m, uint32_t* at, int opcode, AsmInsn_t* in)
{
	if(*at >= m->size || m->kind[*at] != DIS_K_CODE ||
		!Asm_Decode(m->area, m->size, *at, GEN_COUNT, in) ||
		((in->fam << 8) | in->op) != opcode)
		return 0;
	*at += in->len;
	return 1;
}

int Compat_BootProduct(const uint8_t* file, uint32_t size, char* out, size_t capacity)
{
	DisMap_t m;
	uint32_t declared, actual, off;
	const char* found = NULL;
	if(!file || size <= 16 || size > COMPAT_MAX_PROGRAM || Read32(file) != 16 ||
		Read32(file+8) || Read32(file+12))
		return 0;
	declared = Read32(file+4);
	actual = size-16;
	if(!declared || declared > COMPAT_MAX_PROGRAM || declared > actual+65536 ||
		!Dis_Analyze(file, size, GEN_COUNT, NULL, &m))
		return 0;

	/* The disassembler reports a shortened data suffix once. Never read
	 * past the available bytes, or infer a name from an unrelated string. */
	if(m.problems != (declared > actual))
	{
		Dis_FreeMap(&m);
		return 0;
	}
	for(off=0; off<m.size; ++off)
	{
		AsmInsn_t a, b, literal, branch, op;
		uint32_t pos = off, len;
		const char* name;
		if(m.area[off] != 4 || !ReadOp(&m,&pos,4,&a) ||
			!ReadOp(&m,&pos,0x80e8,&op) || !ReadOp(&m,&pos,4,&b) || a.v[0] != b.v[0] ||
			!ReadOp(&m,&pos,5,&literal) || literal.targetKind != 2 || literal.target >= m.size ||
			!ReadOp(&m,&pos,0x69,&op) || !ReadOp(&m,&pos,6,&branch) ||
			!ReadOp(&m,&pos,0x15,&op) || branch.target >= m.size || m.kind[branch.target] != DIS_K_CODE)
			continue;
		len = Dis_StringLength(&m, literal.target);
		name = (const char*)m.area + literal.target;
		if(len < 3 || len >= capacity || len >= m.size-literal.target ||
			strspn(name,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != len ||
			(found && strcmp(name,found)))
		{
			found = NULL;
			break;
		}
		found = name;
	}
	if(found) strcpy(out,found);
	Dis_FreeMap(&m);
	return found != NULL;
}

int Compat_SlotFit(const uint8_t* file, uint32_t size)
{
	CompatResult_t result;
	uint32_t i;
	int fit = 0;
	if(!Compat_CheckProgramOffline(file,size,&result) || result.problems ||
		result.evidenceCount != result.evidenceTotal)
		return 0;
	for(i=0; i<result.evidenceCount; ++i)
	{
		const CompatEvidence_t* e = &result.evidence[i];
		if(e->kind != 4) continue;
		if(e->value >= e->aux) return -1;
		fit = 1;
	}
	return fit;
}
