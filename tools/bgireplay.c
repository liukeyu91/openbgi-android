/* This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 * Offline replay of unpacked programs through the source tree's host inspector.
 */
#include <inttypes.h>
#include "bgi/compat.h"
#include "bgi/display.h"
#include "bgi/os.h"
#include "bgi/snd/wavemaster.h"
#include "bgi/version.h"
#include "bgi/vm.h"

typedef struct ReplayProgram {
	const char* name;
	uint32_t size;
	int analyzable;
	CompatResult_t result;
} ReplayProgram;

static const char* const axes[] = {
	"screenModes", "seSlots", "richTextMetrics",
	"textLayoutQueryReversed", "spriteBitmapQuery"
};

/* Preserve valid UTF-8; escape malformed native filename bytes as U+00xx.
 * Quotes, backslashes and every JSON control byte are always escaped. */
static void JsonString(const char* text)
{
	const unsigned char* p = (const unsigned char*)text;
	putchar('"');
	while(*p)
	{
		unsigned c = *p;
		if(c == '"' || c == '\\') { putchar('\\'); putchar((int)c); ++p; }
		else if(c < 32) { printf("\\u%04x", c); ++p; }
		else if(c < 128) { putchar((int)c); ++p; }
		else
		{
			unsigned n = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
			unsigned i;
			for(i = 1; i < n; ++i)
				if(!p[i] || p[i] < 0x80 || p[i] > 0xbf) break;
			if(n && i == n && !(c == 0xe0 && p[1] < 0xa0) &&
				!(c == 0xed && p[1] >= 0xa0) && !(c == 0xf0 && p[1] < 0x90) &&
				!(c == 0xf4 && p[1] >= 0x90))
			{
				for(i = 0; i < n; ++i) putchar(p[i]);
				p += n;
			}
			else { printf("\\u%04x", c); ++p; }
		}
	}
	putchar('"');
}

static void JsonProfile(const EngineProfile_t* profile)
{
	const EngineProfile_t* previous = gEngine;
	unsigned i;
	gEngine = profile;
	Display_InitSizeTable();
	printf("{\"name\":"); JsonString(profile->name);
	printf(",\"generation\":"); JsonString(kGenNames[profile->gen]);
	printf(",\"compat\":%u,\"tagShift\":%u", (unsigned)profile->compat, (unsigned)profile->tagShift);
	printf(",\"tagCode\":%" PRIu32 ",\"tagData\":%" PRIu32 ",\"tagHeap\":%" PRIu32,
		profile->tagCode, profile->tagData, profile->tagHeap);
	printf(",\"dynFirst\":%" PRIu32 ",\"dynCount\":%" PRIu32 ",\"heapLimit\":%" PRIu32,
		profile->dynFirst, profile->dynCount, profile->heapLimit);
	printf(",\"bootCode\":%" PRIu32 ",\"bootData\":%" PRIu32, profile->bootCode, profile->bootData);
	printf(",\"seSlots\":%u,\"screenModes\":%u,\"richTextMetrics\":%u,\"textLayoutQueryReversed\":%u,\"spriteBitmapQuery\":%u",
		(unsigned)profile->seSlots, (unsigned)profile->screenModes, (unsigned)profile->richTextMetrics,
		(unsigned)profile->textLayoutQueryReversed, (unsigned)profile->spriteBitmapQuery);
	printf(",\"displayModeCount\":%u,\"effectiveSeSlots\":%u,\"screenWidths\":[",
		(unsigned)Display_ModeCount(), (unsigned)Wm_SeSlotCount());
	for(i = 0; i < BGI_COUNTOF(gScreenWidths); ++i)
		printf("%s%u", i ? "," : "", (unsigned)gScreenWidths[i]);
	printf("],\"screenHeights\":[");
	for(i = 0; i < BGI_COUNTOF(gScreenHeights); ++i)
		printf("%s%u", i ? "," : "", (unsigned)gScreenHeights[i]);
	printf("]}");
	gEngine = previous;
	Display_InitSizeTable();
}

static const char* Basename(const char* path)
{
	const char* name = path;
	for(; *path; ++path) if(*path == '/' || *path == '\\') name = path + 1;
	return name;
}

/* Read at most MAX_PROGRAM+1 bytes, detecting growth, short reads and close
 * failures too. No archive or engine asset lookup is involved. */
static uint8_t* ReadProgram(const char* path, uint32_t* size)
{
	FILE* file = fopen(path, "rb");
	uint8_t* data;
	size_t count;
	int failed;
	if(!file) { fprintf(stderr, "bgireplay: cannot open program: %s\n", path); return NULL; }
	data = (uint8_t*)malloc((size_t)COMPAT_MAX_PROGRAM + 1);
	if(!data) { fclose(file); fprintf(stderr, "bgireplay: out of memory\n"); return NULL; }
	count = fread(data, 1, (size_t)COMPAT_MAX_PROGRAM + 1, file);
	failed = ferror(file) || (!feof(file) && count <= COMPAT_MAX_PROGRAM);
	if(fclose(file)) failed = 1;
	if(failed || count > COMPAT_MAX_PROGRAM)
	{
		fprintf(stderr, "bgireplay: %s: %s\n", path, count > COMPAT_MAX_PROGRAM ? "program exceeds 8 MiB" : "program read failed");
		free(data);
		return NULL;
	}
	*size = (uint32_t)count;
	return data;
}

static void JsonProgram(const ReplayProgram* program)
{
	const CompatResult_t* r = &program->result;
	unsigned i;
	printf("{\"name\":"); JsonString(program->name);
	printf(",\"size\":%" PRIu32 ",\"analyzable\":%s,\"instructions\":%" PRIu32 ",\"problems\":%" PRIu32
		",\"issueTotal\":%" PRIu32 ",\"issues\":[", program->size, program->analyzable ? "true" : "false",
		r->instructions, r->problems, r->total);
	for(i = 0; i < (unsigned)r->count; ++i)
	{
		const CompatIssue_t* issue = &r->issues[i];
		printf("%s{\"opcode\":%" PRIu32 ",\"offset\":%" PRIu32 ",\"kind\":%u}",
			i ? "," : "", issue->opcode, issue->offset, (unsigned)issue->kind);
	}
	printf("],\"codeReads\":%" PRIu32 ",\"evidenceTotal\":%" PRIu32 ",\"evidence\":[", r->codeReads, r->evidenceTotal);
	for(i = 0; i < r->evidenceCount; ++i)
	{
		const CompatEvidence_t* e = &r->evidence[i];
		printf("%s{\"kind\":%" PRIu32 ",\"opcode\":%" PRIu32 ",\"offset\":%" PRIu32
			",\"value\":%" PRIu32 ",\"aux\":%" PRIu32 ",\"confidence\":%" PRIu32 "}",
			i ? "," : "", e->kind, e->opcode, e->offset, e->value, e->aux, e->confidence);
	}
	printf("]}");
}

static int ParseSet(const char* spec, unsigned* seen, unsigned values[5])
{
	unsigned i;
	for(i = 0; i < BGI_COUNTOF(axes); ++i)
	{
		size_t n = strlen(axes[i]);
		const char* value;
		unsigned number;
		if(strncmp(spec, axes[i], n) || spec[n] != '=') continue;
		value = spec + n + 1;
		if(!strcmp(value, "0")) number = 0;
		else if(!strcmp(value, i == 0 ? "16" : i == 1 ? "128" : "1")) number = i == 0 ? 16 : i == 1 ? 128 : 1;
		else return 0;
		if(*seen & (1u << i)) return 0;
		*seen |= 1u << i;
		values[i] = number;
		return 1;
	}
	return 0;
}

static int Usage(void)
{
	fprintf(stderr, "usage: bgireplay --profiles [--games PATH]\n"
		"       bgireplay --profile NAME [--games PATH] [--set AXIS=VALUE] PROGRAM...\n"
		"axes: screenModes=0|16, seSlots=0|128, richTextMetrics=0|1,\n"
		"      textLayoutQueryReversed=0|1, spriteBitmapQuery=0|1\n");
	return 1;
}

int main(int argc, char** argv)
{
	const char* games = NULL;
	const char* name = NULL;
	const EngineProfile_t* base;
	const EngineProfile_t* previous;
	EngineProfile_t effective;
	ReplayProgram* programs = NULL;
	unsigned seen = 0, values[5] = {0};
	int profiles = 0, first = argc, i, status = 1;
	if(argc < 2) return Usage();
	for(i = 1; i < argc; ++i)
	{
		if(!strcmp(argv[i], "--profiles"))
		{
			if(profiles || name) return Usage();
			profiles = 1;
		}
		else if(!strcmp(argv[i], "--profile"))
		{
			if(profiles || name || ++i == argc || !*argv[i] || argv[i][0] == '-') return Usage();
			name = argv[i];
		}
		else if(!strcmp(argv[i], "--games"))
		{
			if(games || ++i == argc || !*argv[i] || argv[i][0] == '-') return Usage();
			games = argv[i];
		}
		else if(!strcmp(argv[i], "--set"))
		{
			if(++i == argc || !ParseSet(argv[i], &seen, values)) return Usage();
		}
		else if(argv[i][0] == '-' || !*argv[i]) return Usage();
		else { first = i; break; }
	}
	if(profiles ? (seen || first != argc) : (!name || first == argc || argc - first > 32)) return Usage();
	for(i = first; i < argc; ++i)
		if(!*argv[i] || argv[i][0] == '-') return Usage();
	if(!OS_Init()) { fprintf(stderr, "bgireplay: OS initialization failed\n"); return 1; }
	Engine_ResetGames();
	if(games && !Engine_LoadGamesJson(games))
	{
		fprintf(stderr, "bgireplay: cannot load games configuration: %s\n", games);
		goto done;
	}
	if(profiles)
	{
		printf("{\"core\":\"openbgi-android/static\",\"platform\":\"host\",\"profiles\":[");
		for(i = 0; i < Engine_ProfileCount(); ++i)
		{
			if(i) putchar(',');
			JsonProfile(Engine_ProfileAt(i));
		}
		printf("]}\n");
	}
	else
	{
		if(!Engine_SelectProfile(name)) { fprintf(stderr, "bgireplay: unknown profile: %s\n", name); goto done; }
		base = gEngine;
		effective = *base;
		if(seen & 1u) effective.screenModes = (int)values[0];
		if(seen & 2u) effective.seSlots = (int)values[1];
		if(seen & 4u) effective.richTextMetrics = (int)values[2];
		if(seen & 8u) effective.textLayoutQueryReversed = (int)values[3];
		if(seen & 16u) effective.spriteBitmapQuery = (int)values[4];
		programs = (ReplayProgram*)calloc((size_t)(argc - first), sizeof *programs);
		if(!programs) { fprintf(stderr, "bgireplay: out of memory\n"); goto done; }
		previous = gEngine;
		gEngine = &effective;
		Vm_TablesInit();
		for(i = first; i < argc; ++i)
		{
			ReplayProgram* p = &programs[i - first];
			uint8_t* data = ReadProgram(argv[i], &p->size);
			if(!data) { gEngine = previous; goto done; }
			p->name = Basename(argv[i]);
			p->analyzable = Compat_CheckProgram(data, p->size, &p->result);
			free(data);
		}
		gEngine = previous;
		printf("{\"core\":\"openbgi-android/static\",\"platform\":\"host\",\"baseProfile\":"); JsonString(base->name);
		printf(",\"effectiveProfile\":"); JsonProfile(&effective);
		printf(",\"overrides\":{");
		for(i = 0; i < (int)BGI_COUNTOF(axes); ++i)
			if(seen & (1u << i))
			{
				if(seen & ((1u << i) - 1)) putchar(',');
				JsonString(axes[i]); printf(":%u", values[i]);
			}
		printf("},\"programs\":[");
		for(i = first; i < argc; ++i)
		{
			if(i != first) putchar(',');
			JsonProgram(&programs[i - first]);
		}
		printf("]}\n");
	}
	if(fflush(stdout) || ferror(stdout)) fprintf(stderr, "bgireplay: JSON output failed\n");
	else status = 0;
done:
	free(programs);
	OS_Shutdown();
	return status;
}
