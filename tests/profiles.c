/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * P5.0 effective-profile baseline.  No window, sound device or VM is run.
 * --dump writes stable TSV only to stdout; checks/loader diagnostics go to
 * stderr.  The opcode semantics columns are SOURCE-DERIVED, not executed.
 * Scratch files follow tests/games.c: BGI_TEST_TMP, else current directory.
 */
#include "bgi/version.h"
#include "bgi/display.h"
#include "bgi/os.h"
#include "bgi/snd/wavemaster.h"

static int gChecks, gFails, gDump;
static char gInput[0x400], gSaved[0x400], gFormatted[0x400];

/* Return a status as well as recording the check: callers must guard pointers. */
static int Check(int ok, const char* expr, int line)
{
	gChecks++;
	if(!ok)
	{
		fprintf(stderr, "profiles: FAIL line %d: %s\n", line, expr);
		gFails++;
	}
	return ok;
}
#define CHECK(c) Check(!!(c), #c, __LINE__)

typedef struct Snapshot
{
	EngineProfile_t p;
	char name[ENGINE_PROFILE_NAME_MAX];
	int widths[16], heights[16], modes, se;
} Snapshot_t;

static const int kWidths[5][16] = {
	{320, 640, 800, 1024},
	{320, 640, 800, 1024, 1152, 1280, 1600},
	{320, 640, 800, 1024, 1024, 1024, 1280, 1920},
	{320, 640, 800, 1024, 1024, 1280, 1280, 1920},
	{320, 640, 800, 1024, 1024, 1280, 1280, 1920, 1920, 2560, 2560, 3840, 3840, 1600, 1366, 960}
};
static const int kHeights[5][16] = {
	{240, 480, 600, 768},
	{240, 480, 600, 768, 864, 960, 1200},
	{240, 480, 600, 768, 576, 600, 720, 1080},
	{240, 480, 600, 768, 576, 960, 720, 1440},
	{240, 480, 600, 768, 576, 960, 720, 1440, 1080, 1920, 1440, 2880, 2160, 900, 768, 540}
};

static const EngineProfile_t* Named(const char* name)
{
	int i;
	for(i = 0; i < Engine_ProfileCount(); i++)
	{
		const EngineProfile_t* p = Engine_ProfileAt(i);
		if(p && p->name && strcmp(p->name, name) == 0)
			return p;
	}
	return NULL;
}

static int Select(const char* name)
{
	if(!CHECK(Engine_SelectProfile(name)))
		return 0;
	Display_InitSizeTable();
	return 1;
}

/* Compare every named field, never structure padding or borrowed name storage. */
static void EqualProfile(const EngineProfile_t* a, const EngineProfile_t* b, int names)
{
	if(!CHECK(a != NULL && b != NULL))
		return;
	if(names)
		CHECK(a->name && b->name && strcmp(a->name, b->name) == 0);
#define FIELD(f) CHECK(a->f == b->f)
	FIELD(gen); FIELD(compat); FIELD(tagShift); FIELD(tagCode); FIELD(tagData);
	FIELD(tagHeap); FIELD(dynFirst); FIELD(dynCount); FIELD(heapLimit);
	FIELD(bootCode); FIELD(bootData); FIELD(seSlots); FIELD(screenModes);
	FIELD(richTextMetrics); FIELD(textLayoutQueryReversed); FIELD(spriteBitmapQuery);
#undef FIELD
}

static void EqualArrays(const int* w, const int* h)
{
	int j;
	for(j = 0; j < 16; j++)
	{
		CHECK(gScreenWidths[j] == w[j]);
		CHECK(gScreenHeights[j] == h[j]);
	}
}

static void Header(void)
{
	int j;
	printf("core\tsource\tname\tgen\tcompat\ttagShift\ttagCode\ttagData\ttagHeap\tdynFirst\tdynCount\theapLimit\tbootCode\tbootData\tseSlots_raw\tseSlots_effective\tscreenModes_raw\tscreenModes_effective");
	for(j = 0; j < 16; j++)
		printf("\tw%d\th%d", j, j);
	printf("\tsetter_first\tsetter_last\tset_first_rc\tset_last_rc\tset_negative_rc\tset_past_rc\tset_zero_width_rc\tset_zero_height_rc\tset_negative_width_rc\tset_negative_height_rc\tgen_has_8160\t929C_source-derived\t929B_source-derived_push_order\t9138_source-derived_param_0x10\tsource_files\n");
}

/* Exercise the actual setter, including entries outside ModeCount in old builds.
 * Its callable bound and the generation's opcode availability are independent. */
static void Walk(const char* source)
{
	int i, n = Engine_ProfileCount();
	CHECK(n > 0 && n <= ENGINE_PROFILES_MAX);
	CHECK(Engine_ProfileAt(-1) == NULL);
	CHECK(Engine_ProfileAt(n) == NULL);
	for(i = 0; i < n; i++)
	{
		const EngineProfile_t* p = Engine_ProfileAt(i);
		int w[16], h[16], j, table, count, last, r[8];
		if(!CHECK(p && p->name))
			continue;
		if(!Select(p->name))
			continue;
		if(!CHECK(p->gen >= GEN_FIRST && p->gen < GEN_COUNT))
			continue;
		table = p->screenModes == 16 ? 4 : p->gen <= GEN_1_66 ? 0 : p->gen >= GEN_1_659 ? 3 : p->gen >= GEN_1_492 ? 2 : 1;
		count = p->screenModes == 16 ? 16 : p->gen >= GEN_1_492 ? 8 : 4;
		CHECK(Display_ModeCount() == count);
		CHECK(Wm_SeSlotCount() == (p->seSlots == 128 ? 128 : 64));
		/* Walk covers legacy inputs only: all three contracts inherit display. */
		CHECK(p->richTextMetrics == (p->screenModes == 16));
		CHECK(p->textLayoutQueryReversed == (p->screenModes == 16));
		CHECK(p->spriteBitmapQuery == (p->screenModes == 16));
		EqualArrays(kWidths[table], kHeights[table]);
		for(j = 0; j < 16; j++)
		{
			w[j] = gScreenWidths[j];
			h[j] = gScreenHeights[j];
		}
		last = p->screenModes == 16 ? 15 : 7;
		r[0] = Display_SetSizeEntry(0, 333, 222);
		r[1] = Display_SetSizeEntry(last, 777, 555);
		CHECK(r[0] == 0 && r[1] == 0);
		CHECK(gScreenWidths[0] == 333 && gScreenHeights[0] == 222);
		CHECK(gScreenWidths[last] == 777 && gScreenHeights[last] == 555);
		r[2] = Display_SetSizeEntry(-1, 1, 1);
		r[3] = Display_SetSizeEntry(last + 1, 1, 1);
		r[4] = Display_SetSizeEntry(0, 0, 1);
		r[5] = Display_SetSizeEntry(last, 1, 0);
		r[6] = Display_SetSizeEntry(0, -1, 1);
		r[7] = Display_SetSizeEntry(last, 1, -1);
		CHECK(r[2] == 1 && r[3] == 1);
		CHECK(r[4] == 2 && r[5] == 2 && r[6] == 2 && r[7] == 2);
		CHECK(Display_SetSizeEntry(last + 1, 0, 0) == 1); /* index wins */
		for(j = 0; j < 16; j++)
		{
			CHECK(gScreenWidths[j] == (j == 0 ? 333 : j == last ? 777 : w[j]));
			CHECK(gScreenHeights[j] == (j == 0 ? 222 : j == last ? 555 : h[j]));
		}
		Display_InitSizeTable();
		EqualArrays(w, h);
		CHECK(OpSet_Has(OPFAM_81, 0x60, p->gen) == (p->gen >= GEN_1_492));
		if(gDump)
		{
			printf("openbgi-android\t%s\t%s\t%s\t%d\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%d\t%d",
				source, p->name, kGenNames[p->gen], p->compat, p->tagShift,
				(unsigned)p->tagCode, (unsigned)p->tagData, (unsigned)p->tagHeap,
				(unsigned)p->dynFirst, (unsigned)p->dynCount, (unsigned)p->heapLimit,
				(unsigned)p->bootCode, (unsigned)p->bootData, p->seSlots, Wm_SeSlotCount(), p->screenModes, Display_ModeCount());
			for(j = 0; j < 16; j++)
				printf("\t%d\t%d", gScreenWidths[j], gScreenHeights[j]);
			printf("\t0\t%d", last);
			for(j = 0; j < 8; j++)
				printf("\t%d", r[j]);
			printf("\t%d\t%s\t%s\t%s\t%s\n", OpSet_Has(OPFAM_81, 0x60, p->gen),
				p->richTextMetrics ? "TextMetrics_Save()" : "lines",
				p->textLayoutQueryReversed ? "out,no (pop no then out)" : "no,out (pop out then no)",
				p->spriteBitmapQuery ? "sprite.bmp1;return 0" : "DispObj_GetParam fallback;return 0xffff0001",
				"src/core/version.c;inc/bgi/version.h;src/sys/display.c;src/snd/wm/wavemaster.c;src/vm/checks.c;src/vm/opset.c;src/vm/ops_gfx2.c;src/gfx/sprite.c;src/gfx/dispobj.c");
		}
	}
}

static void BuiltinChecks(void)
{
	int i;
	static const char* const early[] = {"1.58", "1.64", "1.66", "1.69/444"};
	CHECK(Engine_ProfileCount() == 26);
	for(i = 0; i < 4; i++)
	{
		const EngineProfile_t* p = Named(early[i]);
		if(!CHECK(p != NULL) || !Select(early[i]))
			continue;
		CHECK(Display_ModeCount() == 4);
		CHECK(p->tagShift == (i == 3 ? 25 : 24));
		CHECK(p->tagCode == (i == 3 ? 8u : 17u));
		CHECK(p->tagData == (i == 3 ? 9u : 16u));
		CHECK(p->tagHeap == (i == 3 ? 10u : 18u));
		CHECK(p->dynFirst == (i == 3 ? 16u : 64u));
		CHECK(p->dynCount == (i == 3 ? 48u : 192u));
		CHECK(p->heapLimit == (i == 3 ? 0x2000000u : 0x1000000u));
		CHECK(p->bootCode == 0x40000 && p->bootData == 0x40000);
	}
	for(i = GEN_1_69_444; i <= GEN_1_69_472; i++)
		if(Select(kGenNames[i]))
		{
			int j, nonzero = 0;
			for(j = 0; j < 16; j++)
				if(gScreenWidths[j] && gScreenHeights[j]) nonzero++;
			CHECK(Display_ModeCount() == 4 && nonzero == 7);
		}
	if(Select("1.492")) EqualArrays(kWidths[2], kHeights[2]);
	if(Select("1.494")) EqualArrays(kWidths[2], kHeights[2]);
	if(Select("1.659"))
	{
		CHECK(Wm_SeSlotCount() == 64 && Display_ModeCount() == 8);
		CHECK(gScreenWidths[8] == 0 && gScreenHeights[8] == 0);
	}
	if(Select("1.659.8"))
	{
		CHECK(gEngine->gen == GEN_1_659);
		CHECK(Wm_SeSlotCount() == 128 && Display_ModeCount() == 16);
		CHECK(gScreenWidths[8] == 1920 && gScreenHeights[8] == 1080);
		CHECK(gScreenWidths[15] == 960 && gScreenHeights[15] == 540);
	}
	if(Select("1.680"))
	{
		CHECK(gEngine->gen == GEN_1_680 && gEngine->compat == 172);
		CHECK(gEngine->tagShift == 28 && gEngine->tagCode == 1 && gEngine->tagData == 2 && gEngine->tagHeap == 3);
		CHECK(gEngine->dynFirst == 4 && gEngine->dynCount == 0 && gEngine->heapLimit == 0x4000000);
		CHECK(gEngine->bootCode == 0x800000 && gEngine->bootData == 0x400000);
		CHECK(gEngine->seSlots == 128 && gEngine->screenModes == 16);
	}
}

static int WriteInput(const char* text)
{
	return CHECK(OS_WriteNativeFile(gInput, text, (uint32_t)strlen(text)));
}

static void RoundTrip(void)
{
	Snapshot_t snapshots[ENGINE_PROFILES_MAX];
	char *text, *after;
	uint8_t* bytes;
	size_t len = 0, afterLen = 0;
	uint32_t fileLen = 0;
	int i, j, n = Engine_ProfileCount(), games = Engine_GameCount();
	if(!CHECK(n > 0 && n <= ENGINE_PROFILES_MAX)) return;
	for(i = 0; i < n; i++)
	{
		const EngineProfile_t* p = Engine_ProfileAt(i);
		if(!CHECK(p && p->name)) return;
		snapshots[i].p = *p;
		snprintf(snapshots[i].name, sizeof snapshots[i].name, "%s", p->name);
		snapshots[i].p.name = snapshots[i].name;
		if(!Select(p->name)) return;
		snapshots[i].modes = Display_ModeCount();
		snapshots[i].se = Wm_SeSlotCount();
		for(j = 0; j < 16; j++)
		{
			snapshots[i].widths[j] = gScreenWidths[j];
			snapshots[i].heights[j] = gScreenHeights[j];
		}
	}
	text = Engine_FormatGamesJson(&len);
	if(!CHECK(text != NULL)) return;
	CHECK(len == strlen(text));
	CHECK(strstr(text, "\"seSlots\"") && strstr(text, "\"screenModes\"") && strstr(text, "\"generation\""));
	/* Check both writer entry points against the exact formatter bytes. */
	if(!CHECK(OS_WriteNativeFile(gFormatted, text, (uint32_t)len))) { free(text); return; }
	if(!CHECK(Engine_SaveGamesJson(gSaved))) { free(text); return; }
	bytes = OS_ReadNativeFile(gSaved, &fileLen);
	if(CHECK(bytes != NULL))
	{
		CHECK(fileLen == len && memcmp(bytes, text, len) == 0); /* text bytes only */
		free(bytes);
	}
	for(j = 0; j < 2; j++)
	{
		Engine_ResetGames();
		CHECK(Engine_LoadGamesJson(j == 0 ? gSaved : gFormatted) == games);
		CHECK(Engine_ProfileCount() == n);
		for(i = 0; i < n; i++)
		{
			const EngineProfile_t* p = Engine_ProfileAt(i);
			EqualProfile(p, &snapshots[i].p, 1); /* order as well as all fields */
			if(p && p->name && Select(p->name))
			{
				CHECK(Display_ModeCount() == snapshots[i].modes);
				CHECK(Wm_SeSlotCount() == snapshots[i].se);
				EqualArrays(snapshots[i].widths, snapshots[i].heights);
			}
		}
		after = Engine_FormatGamesJson(&afterLen);
		if(CHECK(after != NULL))
		{
			CHECK(afterLen == len && strcmp(after, text) == 0);
			free(after);
		}
	}
	free(text);
}

static void ExternalChecks(void)
{
	const EngineProfile_t* p;
	/* 1.659.8 is a profile alias, not a generation name.  The omitted-gen
	 * entry is rejected, then MergeDefaults restores the real HD profile. */
	if(!WriteInput("{\"profiles\":[{\"name\":\"1.659.8\",\"compat\":999},{\"name\":\"1.494\"}],\"games\":[]}")) return;
	Engine_ResetGames();
	CHECK(Engine_LoadGamesJson(gInput) > 0);
	if(Select("1.659.8")) CHECK(gEngine->compat == 172 && gEngine->screenModes == 16 && gEngine->seSlots == 128);
	p = Engine_ProfileAt(0);
	CHECK(p && p->name && strcmp(p->name, "1.494") == 0);

	if(!WriteInput("{\"profiles\":[\n"
		"{\"name\":\"1.659\",\"compat\":171,\"seSlots\":128,\"screenModes\":16},\n"
		"{\"name\":\"1.494\"},\n"
		"{\"name\":\"custom-wide\",\"generation\":\"1.659\",\"screenModes\":16},\n"
		"{\"name\":\"custom-se\",\"generation\":\"1.659\",\"seSlots\":128},\n"
		"{\"name\":\"normalized\",\"generation\":\"1.680\",\"seSlots\":127,\"screenModes\":15},\n"
		"{\"name\":\"layout-all\",\"generation\":\"1.659\",\"compat\":170,\"tagShift\":25,\"tagCode\":6,\"tagData\":7,\"tagHeap\":8,\"dynFirst\":9,\"dynCount\":11,\"heapLimit\":123456,\"bootCode\":23456,\"bootData\":34567,\"seSlots\":-1,\"screenModes\":-16},\n"
		"{\"name\":\"1.659.8\",\"generation\":\"1.659\"},\n"
		"{\"name\":\"unknown-name\"},{\"name\":\"unknown-gen\",\"generation\":\"9.999\"},{\"generation\":\"1.659\"}\n"
		"],\"games\":[]}")) return;
	Engine_ResetGames();
	CHECK(Engine_LoadGamesJson(gInput) > 0);
	CHECK(Engine_ProfileCount() == 30);
	CHECK(Named("unknown-name") == NULL && Named("unknown-gen") == NULL);
	p = Engine_ProfileAt(0);
	CHECK(p && p->name && strcmp(p->name, "1.659") == 0);
	if(Select("1.659")) CHECK(gEngine->compat == 171 && Wm_SeSlotCount() == 128 && Display_ModeCount() == 16);
	EqualProfile(Named("1.494"), Engine_ProfileOfGen(GEN_1_494), 1);
	EqualProfile(Named("1.659.8"), Engine_ProfileOfGen(GEN_1_659), 0);
	if(Select("custom-wide")) CHECK(gEngine->gen == GEN_1_659 && Wm_SeSlotCount() == 64 && Display_ModeCount() == 16);
	if(Select("custom-se")) CHECK(gEngine->gen == GEN_1_659 && Wm_SeSlotCount() == 128 && Display_ModeCount() == 8);
	if(Select("normalized")) CHECK(gEngine->seSlots == 0 && gEngine->screenModes == 0 && Wm_SeSlotCount() == 64 && Display_ModeCount() == 8);
	if(Select("layout-all"))
	{
		CHECK(gEngine->compat == 170 && gEngine->tagShift == 25);
		CHECK(gEngine->tagCode == 6 && gEngine->tagData == 7 && gEngine->tagHeap == 8);
		CHECK(gEngine->dynFirst == 9 && gEngine->dynCount == 11 && gEngine->heapLimit == 123456);
		CHECK(gEngine->bootCode == 23456 && gEngine->bootData == 34567);
		CHECK(gEngine->seSlots == 0 && gEngine->screenModes == 0);
	}
	/* The seven valid entries keep file order; all missing defaults follow. */
	{
		static const char* const order[] = {"1.659", "1.494", "custom-wide", "custom-se", "normalized", "layout-all", "1.659.8", "1.58"};
		int i;
		for(i = 0; i < (int)BGI_COUNTOF(order); i++)
		{
			p = Engine_ProfileAt(i);
			CHECK(p && p->name && strcmp(p->name, order[i]) == 0);
		}
	}
	Walk("synthetic-external+merged-defaults");
	RoundTrip();
}

/* New fields distinguish omission (legacy inheritance) from explicit zero.
 * Keep these rows out of --dump so its legacy columns compare with P5.0. */
static void CapabilityConfigChecks(void)
{
	int i;
	static const struct { const char* name; int modes, se, metrics, reversed, sprite; } cases[] = {
		{"legacy", 16, 64, 1, 1, 1},
		{"display-only", 16, 64, 0, 0, 0},
		{"audio-only", 8, 128, 0, 0, 0},
		{"metrics-only", 8, 64, 1, 0, 0},
		{"query-only", 8, 64, 0, 1, 0},
		{"sprite-only", 8, 64, 0, 0, 1},
		{"bad-on", 16, 64, 1, 1, 1},
		{"bad-off", 8, 64, 0, 0, 0},
		{"fraction-on", 16, 64, 1, 1, 1},
		{"bool", 8, 64, 1, 0, 1}
	};
	if(!WriteInput("{\"profiles\":["
		"{\"name\":\"legacy\",\"generation\":\"1.659\",\"screenModes\":16},"
		"{\"name\":\"display-only\",\"generation\":\"1.659\",\"screenModes\":16,\"richTextMetrics\":0,\"textLayoutQueryReversed\":0,\"spriteBitmapQuery\":0},"
		"{\"name\":\"audio-only\",\"generation\":\"1.659\",\"seSlots\":128},"
		"{\"name\":\"metrics-only\",\"generation\":\"1.659\",\"richTextMetrics\":1},"
		"{\"name\":\"query-only\",\"generation\":\"1.659\",\"textLayoutQueryReversed\":1},"
		"{\"name\":\"sprite-only\",\"generation\":\"1.659\",\"spriteBitmapQuery\":1},"
		"{\"name\":\"bad-on\",\"generation\":\"1.659\",\"screenModes\":16,\"richTextMetrics\":2,\"textLayoutQueryReversed\":-1,\"spriteBitmapQuery\":\"bad\"},"
		"{\"name\":\"bad-off\",\"generation\":\"1.659\",\"richTextMetrics\":2,\"textLayoutQueryReversed\":null,\"spriteBitmapQuery\":{}},"
		"{\"name\":\"fraction-on\",\"generation\":\"1.659\",\"screenModes\":16,\"richTextMetrics\":0.5,\"textLayoutQueryReversed\":-0.5,\"spriteBitmapQuery\":1.5},"
		"{\"name\":\"bool\",\"generation\":\"1.659\",\"richTextMetrics\":true,\"textLayoutQueryReversed\":false,\"spriteBitmapQuery\":true}"
		"],\"games\":[]}")) return;
	Engine_ResetGames();
	CHECK(Engine_LoadGamesJson(gInput) > 0);
	for(i = 0; i < (int)BGI_COUNTOF(cases); i++)
	{
		if(!Select(cases[i].name)) continue;
		CHECK(Display_ModeCount() == cases[i].modes);
		CHECK(Wm_SeSlotCount() == cases[i].se);
		CHECK(gEngine->richTextMetrics == cases[i].metrics);
		CHECK(gEngine->textLayoutQueryReversed == cases[i].reversed);
		CHECK(gEngine->spriteBitmapQuery == cases[i].sprite);
		CHECK(gEngine->gen == GEN_1_659 && gEngine->tagShift == 26);
	}
	RoundTrip();
}

int main(int argc, char** argv)
{
	const char* tmp = getenv("BGI_TEST_TMP");
	int a, b, c;
	if(argc == 2 && strcmp(argv[1], "--dump") == 0) gDump = 1;
	else if(argc != 1)
	{
		fprintf(stderr, "usage: test_profiles [--dump]\n");
		return 2;
	}
	a = snprintf(gInput, sizeof gInput, "%s/bgi_test_profiles_input.json", tmp ? tmp : ".");
	b = snprintf(gSaved, sizeof gSaved, "%s/bgi_test_profiles_saved.json", tmp ? tmp : ".");
	c = snprintf(gFormatted, sizeof gFormatted, "%s/bgi_test_profiles_formatted.json", tmp ? tmp : ".");
	if(!CHECK(a > 0 && (size_t)a < sizeof gInput && b > 0 && (size_t)b < sizeof gSaved && c > 0 && (size_t)c < sizeof gFormatted)) return 1;
	if(!CHECK(OS_Init())) return 1;
	Engine_ResetGames();
	if(gDump) Header();
	BuiltinChecks();
	Walk("builtin");
	RoundTrip();
	ExternalChecks();
	CapabilityConfigChecks();
	Engine_ResetGames();
	Display_InitSizeTable();
	remove(gInput);
	remove(gSaved);
	remove(gFormatted);
	OS_Shutdown();
	CHECK(fflush(stdout) == 0 && !ferror(stdout));
	fprintf(stderr, "profiles: %d checks, %d failed\n", gChecks, gFails);
	return gFails ? 1 : 0;
}
