/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "bgi/compat.h"
#include "bgi/version.h"
#include "bgi/vm.h"
#include "bgi/os.h"
#include <stdio.h>

static int failures;
#define CHECK(c)                                        \
	do                                                  \
	{                                                   \
		if(!(c))                                        \
		{                                               \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failures++;                                 \
		}                                               \
	} while(0)
static void Put32(uint8_t* p, uint32_t n)
{
	p[0] = (uint8_t)n;
	p[1] = (uint8_t)(n >> 8);
	p[2] = (uint8_t)(n >> 16);
	p[3] = (uint8_t)(n >> 24);
}
static int CheckMode(const uint8_t* code, uint32_t size, CompatResult_t* result, int offline)
{
	uint8_t file[4096] = {0};
	if(size > sizeof file - 16) return 0;
	Put32(file, 16);
	Put32(file + 4, size);
	memcpy(file + 16, code, size);
	return offline ? Compat_CheckProgramOffline(file, 16 + size, result) : Compat_CheckProgram(file, 16 + size, result);
}
static int Check(const uint8_t* code, uint32_t size, CompatResult_t* result)
{
	return CheckMode(code, size, result, 0);
}
static int CheckOffline(const uint8_t* code, uint32_t size, CompatResult_t* result)
{
	return CheckMode(code, size, result, 1);
}
static void ProductChecks(void)
{
	/* local 8, product, local 8, literal at 18, streq, branch to return */
	const uint8_t body[] = {4,8,0,0x80,0xe8,4,8,0,5,10,0,0x69,6,5,0,0x15,1,0x17,
		'N','e','w','_','0','7',0};
	uint8_t file[16 + sizeof body] = {16};
	char id[64];
	memcpy(file+16,body,sizeof body);
	Put32(file+4,sizeof body);
	CHECK(Compat_BootProduct(file,sizeof file,id,sizeof id) && !strcmp(id,"New_07"));
	Put32(file+4,sizeof body+420);
	CHECK(Compat_BootProduct(file,sizeof file,id,sizeof id) && !strcmp(id,"New_07"));
	CHECK(!Compat_BootProduct(file,sizeof file-1,id,sizeof id));
	CHECK(!Compat_BootProduct(file,sizeof file,id,5));
	file[16+6]=9;
	CHECK(!Compat_BootProduct(file,sizeof file,id,sizeof id));
	file[16+6]=8;
	file[16+21]=' ';
	CHECK(!Compat_BootProduct(file,sizeof file,id,sizeof id));
	file[16+21]='_';
	Put32(file+4,sizeof body+65537);
	CHECK(!Compat_BootProduct(file,sizeof file,id,sizeof id));
	Put32(file+4,sizeof body);
	file[16]=0x17;
	CHECK(!Compat_BootProduct(file,sizeof file,id,sizeof id));
}

int main(void)
{
	CompatResult_t result;
	VmHandler_t keep;
	const uint8_t vector[] = {0x5d, 0x17}, immediate[] = {0x02, 0x5d, 0, 0, 0, 0x17};
	const uint8_t data[] = {0x05, 4, 0, 0x17, 'a', 0x5d, 'b', 0, 0};
	const uint8_t missing[] = {0xd0, 0x40, 0xd0, 0x40, 0x17};
	const uint8_t muldivStore[] = {0x47, 0x17};
	const uint8_t editAlign[] = {0xb0, 0x2a, 0x17};
	const uint8_t expanded[] = {0x44, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5e, 0x5f, 0x64, 0x65, 0x91, 0xbb, 0x17};
	const uint8_t farJump[] = {0x06, 0xff, 0x7f, 0x16, 0x17}, negativeData[] = {0x05, 0xff, 0xff, 0x17};
	uint8_t bad[16] = {16};
	uint8_t shortened[18] = {16};
	const char json[] = "{\"games\":[{\"match\":\"CompatibilityFixture\",\"profile\":\"1.636\"}]}";
	const uint8_t boot[] = "CompatibilityFixture";
	const uint8_t services[] = {0x77, 0x80, 0x26, 0x81, 0x2c, 0x81, 0x2d, 0x81, 0x39, 0x81, 0xe0, 0x17};
	OS_Init();
	ProductChecks();
	CHECK(!Compat_Configure(NULL, "auto", NULL, 0));
	CHECK(!Compat_Configure(NULL, "not-a-profile", NULL, 0));
	CHECK(Compat_Configure(NULL, "1.492", NULL, 0) != NULL);
	CHECK(Check(muldivStore, sizeof muldivStore, &result) && result.total == 0 && result.problems == 0 && result.instructions == 2);
	CHECK(Compat_Configure(NULL, "1.494", NULL, 0) != NULL);
	CHECK(Check(muldivStore, sizeof muldivStore, &result) && result.problems > 0);
	CHECK(Compat_Configure(NULL, "1.636", NULL, 0) != NULL);
	CHECK(Check(editAlign, sizeof editAlign, &result) && result.total == 0 && result.problems == 0 && result.instructions == 2);
	CHECK(Check(vector, sizeof vector, &result) && result.count == 0 && result.instructions == 2);
	CHECK(Check(expanded, sizeof expanded, &result) && result.total == 0 && result.problems == 0 && result.instructions == 13);
	Put32(shortened + 4, 32);
	shortened[16] = 0x5d;
	shortened[17] = 0x17;
	CHECK(Compat_CheckProgram(shortened, sizeof shortened, &result) && result.total == 0 && result.instructions == 2 && result.problems == 1);
	keep = vm_optable_main[0x5d];
	vm_optable_main[0x5d] = Opcode_NotImplemented;
	CHECK(Check(vector, sizeof vector, &result) && result.count == 1 && result.total == 1);
	CHECK(result.issues[0].opcode == 0x5d && result.issues[0].offset == 0 && result.issues[0].kind == 1);
	CHECK(Check(immediate, sizeof immediate, &result) && result.count == 0 && result.instructions == 2);
	CHECK(Check(data, sizeof data, &result) && result.count == 0 && result.instructions == 2);
	CHECK(Check(farJump, sizeof farJump, &result) && result.problems > 0);
	CHECK(Check(negativeData, sizeof negativeData, &result) && result.problems > 0);
	vm_optable_main[0x5d] = keep;
	CHECK(Check(missing, sizeof missing, &result) && result.total == 1 && result.count == 1);
	CHECK(result.issues[0].opcode == 0xd040 && result.issues[0].kind == 1 && result.issues[0].offset == 0);
	CHECK(Compat_Configure(NULL, "1.616", NULL, 0) != NULL);
	CHECK(Check(services, sizeof services, &result) && result.total == 0 && result.instructions == 7);
	CHECK(Check(missing, sizeof missing, &result) && result.count == 1 && result.issues[0].kind == 2);
	CHECK(Check(vector, sizeof vector, &result) && result.problems > 0); /* cannot decode an older profile's undefined main opcode */
	CHECK(!Compat_CheckProgram(NULL, 0, &result));
	CHECK(!Compat_CheckProgram(bad, sizeof bad, &result));
	Put32(bad + 4, 0xfffffff0u);
	CHECK(!Compat_CheckProgram(bad, sizeof bad, &result));
	CHECK(OS_WriteNativeFile("bin/test_compat_games.json", json, sizeof json - 1));
	CHECK(Compat_Configure("bin/test_compat_games.json", "auto", boot, sizeof boot) != NULL);
	CHECK(!strcmp(gEngine->name, "1.636"));
	CHECK(!Compat_Configure(NULL, "auto", boot, sizeof boot)); /* no leaked game table */
	remove("bin/test_compat_games.json");
	{
		const uint8_t making[] = "MakingLoversFullHD", idle[] = {0x80, 0x52, 0x91, 0x0a, 0x17};
		CHECK(Compat_Configure(NULL, "auto", making, sizeof making) != NULL);
		CHECK(!strcmp(gEngine->name, "1.659.8"));
		CHECK(vm_optable_80[0x52] != NULL && vm_optable_80[0x52] != Opcode_NotImplemented);
		CHECK(Check(idle, sizeof idle, &result) && result.total == 0 && result.instructions == 3);
	}
	{
		const uint8_t love[] = "LovepicalPoppy";
		const uint8_t newer[] = {
			0x12, 0x80, 0x02, 0x03, 1, 0x80, 0x80, 0x80, 0x80, 0x08, 0x7f, 0x13, 4, 0, 0x00, 0x17
		};
		const uint8_t truncated[] = {0x03, 1, 0x01, 0x80};
		const uint8_t scalar[] = {0xe6, 0, 0x80, 0x82, 0x02, 0xe3, 0, 0, 0x40, 0x17};
		CHECK(Compat_Configure(NULL, "auto", love, sizeof love) != NULL);
		CHECK(!strcmp(gEngine->name, "1.680") && VM_TAG_SHIFT == 28);
		CHECK(Check(newer, sizeof newer, &result) && result.total == 0 && result.problems == 0 && result.instructions == 4);
		CHECK(Check(truncated, sizeof truncated, &result) && result.problems > 0);
		CHECK(Check(scalar, sizeof scalar, &result) && result.problems == 0 && result.instructions == 3);
		CHECK(result.total == 0);
	}
	{
		/* Select 8 or 7, store the result in a local, then pass it as the first of three arguments. */
		uint8_t mode[] = {0x04,12,0,8,2,0,8,0,7,0x40,4,4,0,10,2,4,4,0,8,2,0,1,4,12,0,8,2,0x80,0x60,0x17};
		uint8_t pointer[] = {2,8,0,0,4,8,0,0x17,0};
		CHECK(Compat_Configure(NULL,"1.659",NULL,0)!=NULL);
		CHECK(Check(mode,sizeof mode,&result) && result.count==1 && result.issues[0].kind==4 &&
			  result.issues[0].opcode==0x8060 && result.issues[0].offset==27);
		mode[16]=6;
		CHECK(Check(mode,sizeof mode,&result) && !result.count);
		mode[16]=4;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==1);
		CHECK(Compat_Configure(NULL,"1.659.8",NULL,0)!=NULL);
		CHECK(Check(mode,sizeof mode,&result) && !result.count);
		CHECK(Compat_Configure(NULL,"1.680",NULL,0)!=NULL);
		CHECK(Check(pointer,sizeof pointer,&result) && !result.codeReads);
		pointer[4]=16;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==1);
		pointer[1]=9;
		CHECK(Check(pointer,sizeof pointer,&result) && !result.codeReads);
	}
	{
		/* Evidence is emitted at the consuming instruction, in unpacked area coordinates. */
		const uint8_t conditional[] = {4,12,0,8,2,0,8,0,7,0x40,0,1,0,0,0x80,0x60,0x17};
		const uint8_t nonconflict[] = {0,7,0,1,0,0,0x80,0x60,0x17};
		const uint8_t unknownMode[] = {4,12,0,8,2,0,1,0,0,0x80,0x60,0x17};
		const uint8_t partialMode[] = {4,12,0,8,2,4,16,0,8,2,0,7,0x40,0,1,0,0,0x80,0x60,0x17};
		uint8_t pointer[] = {2,8,0,0,4,8,0,0x17,0};
		uint8_t unused[] = {2,8,0,0,4,0x17,0,0,0};
		const uint8_t unknownRead[] = {4,12,0,8,2,8,0,0x17};
		const uint8_t bareRead[] = {0,0,8,0,0x17};
		CHECK(Compat_Configure(NULL,"1.659",NULL,0)!=NULL);
		CHECK(Check(conditional,sizeof conditional,&result) && result.count==1 && result.evidenceTotal==1 && result.evidenceCount==1);
		CHECK(result.evidence[0].kind==1 && result.evidence[0].opcode==0x8060 && result.evidence[0].offset==14 &&
			result.evidence[0].value==((1u<<8)|(1u<<7)) && result.evidence[0].aux==8 && result.evidence[0].confidence==1);
		CHECK(Check(nonconflict,sizeof nonconflict,&result) && !result.count && result.evidenceCount==1);
		CHECK(result.evidence[0].kind==1 && result.evidence[0].value==(1u<<7) && result.evidence[0].offset==6);
		CHECK(Check(unknownMode,sizeof unknownMode,&result) && result.evidenceTotal==0);
		CHECK(Check(partialMode,sizeof partialMode,&result) && result.evidenceTotal==0);
		CHECK(Check(unused,sizeof unused,&result) && result.codeReads==0 && result.evidenceTotal==0);
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==1 && result.evidenceCount==1);
		CHECK(result.evidence[0].kind==2 && result.evidence[0].opcode==8 && result.evidence[0].offset==5 &&
			result.evidence[0].value==0x04000008u && result.evidence[0].aux==1 && result.evidence[0].confidence==2);
		pointer[1]=9;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==0 && result.evidenceCount==1);
		CHECK(result.evidence[0].kind==3 && result.evidence[0].value==0x04000009u && result.evidence[0].aux==1 && result.evidence[0].confidence==1);
		pointer[1]=8; pointer[6]=2; /* One available byte cannot satisfy a four-byte read. */
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==0 && result.evidenceCount==1);
		CHECK(result.evidence[0].kind==3 && result.evidence[0].aux==4);
		pointer[1]=0;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==1 && result.evidence[0].kind==2 && result.evidence[0].aux==4);
		pointer[6]=1;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==1 && result.evidence[0].kind==2 && result.evidence[0].aux==2);
		pointer[6]=3;
		CHECK(Check(pointer,sizeof pointer,&result) && result.codeReads==0 && result.evidenceTotal==0);
		CHECK(Check(unknownRead,sizeof unknownRead,&result) && result.codeReads==0 && result.evidenceTotal==0);
		CHECK(Check(bareRead,sizeof bareRead,&result) && result.codeReads==0 && result.evidenceTotal==0);
	}
	{
		/* Retained evidence truncates independently of totals and existing issues. */
		uint8_t many[(COMPAT_MAX_EVIDENCE+3)*7+1];
		uint32_t i, records=COMPAT_MAX_EVIDENCE+3;
		CHECK(Compat_Configure(NULL,"1.659",NULL,0)!=NULL);
		for(i=0;i<records;++i) {
			uint8_t* p=many+i*7;
			p[0]=2; Put32(p+1,0x04000000u); p[5]=8; p[6]=0;
		}
		many[sizeof many-1]=0x17;
		CHECK(Check(many,sizeof many,&result) && result.codeReads==records && result.evidenceTotal==records &&
			result.evidenceCount==COMPAT_MAX_EVIDENCE && result.count==0 && result.total==0 && result.problems==0);
		CHECK(result.evidence[COMPAT_MAX_EVIDENCE-1].offset==(COMPAT_MAX_EVIDENCE-1)*7+5 &&
			result.evidence[COMPAT_MAX_EVIDENCE-1].kind==2);
	}
	{
		const uint8_t mixed[] = {0x91,0x09,0x91,0xf6,0x17};
		CHECK(Compat_Configure(NULL,"1.640",NULL,0));
		CHECK(Check(mixed,sizeof mixed,&result) && result.total==1 && result.issues[0].opcode==0x9109);
		CHECK(Compat_Configure(NULL,"1.653",NULL,0));
		CHECK(Check(mixed,sizeof mixed,&result) && !result.total && !result.problems && result.instructions==3);
		CHECK(Compat_Configure(NULL,"1.680",NULL,0));
		CHECK(Check(mixed,sizeof mixed,&result) && !result.total && !result.problems);
		CHECK(Engine_OverrideOpcode("91:F6",0));
		Vm_TablesInit();
		CHECK(Check(mixed,sizeof mixed,&result) && result.total==1 && result.issues[0].opcode==0x91f6);
	}
	{
		/* A009: slot then volume. FD1 uses 78+0 and a local volume.
		 * Protocol v2 never publishes these extra offline record kinds. */
		const uint8_t fdShape[] = {0,78,0,0,0x20,4,20,0,8,2,0xa0,9,0x17};
		const uint8_t otherVolume[] = {0,5,0,78,0xa0,9,0x17};
		const uint8_t dynamicSlot[] = {4,20,0,8,2,0,78,0xa0,9,0x17};
		const uint8_t invalidVolume[] = {0,78,1,129,0,0xa0,9,0x17};
		const uint8_t signedAdd[] = {2,255,255,255,255,0,79,0x20,0,64,0xa0,9,0x17};
		const uint8_t overflow[] = {2,255,255,255,127,0,1,0x20,0,64,0xa0,9,0x17};
		uint8_t boundary[] = {1,63,0,0,64,0xa0,9,0x17};
		CHECK(Compat_Configure(NULL,"1.659",NULL,0)!=NULL);
		uint8_t file[16+sizeof fdShape]={16};
		Put32(file+4,sizeof fdShape);
		memcpy(file+16,fdShape,sizeof fdShape);
		CHECK(Compat_SlotFit(file,sizeof file)==-1);
		CHECK(Check(fdShape,sizeof fdShape,&result) && !result.evidenceCount && !result.count);
		CHECK(CheckOffline(fdShape,sizeof fdShape,&result) && result.evidenceCount==1 && result.count==1);
		CHECK(result.issues[0].kind==5 && result.issues[0].opcode==0xa009 && result.issues[0].offset==10);
		CHECK(result.evidence[0].kind==4 && result.evidence[0].opcode==0xa009 && result.evidence[0].offset==10 &&
			result.evidence[0].value==78 && result.evidence[0].aux==64 && result.evidence[0].confidence==1);
		CHECK(CheckOffline(otherVolume,sizeof otherVolume,&result) && result.evidenceCount==1 && !result.count && result.evidence[0].value==5);
		CHECK(CheckOffline(dynamicSlot,sizeof dynamicSlot,&result) && !result.evidenceCount && !result.count);
		CHECK(CheckOffline(invalidVolume,sizeof invalidVolume,&result) && !result.evidenceCount && !result.count);
		CHECK(CheckOffline(signedAdd,sizeof signedAdd,&result) && !result.evidenceCount && !result.count);
		CHECK(CheckOffline(overflow,sizeof overflow,&result) && !result.evidenceCount && !result.count);
		CHECK(CheckOffline(boundary,sizeof boundary,&result) && !result.count && result.evidence[0].value==63);
		boundary[1]=64;
		CHECK(CheckOffline(boundary,sizeof boundary,&result) && result.count==1 && result.evidence[0].value==64);
		boundary[1]=127;
		CHECK(CheckOffline(boundary,sizeof boundary,&result) && result.count==1 && result.evidence[0].value==127);
		CHECK(Engine_ApplyCapabilities(CAP_SE,CAP_SE,0) && CheckOffline(fdShape,sizeof fdShape,&result) &&
			!result.count && result.evidenceCount==1 && result.evidence[0].aux==128);
		CHECK(CheckOffline(boundary,sizeof boundary,&result) && !result.count);
		boundary[1]=128;
		CHECK(CheckOffline(boundary,sizeof boundary,&result) && result.count==1 && result.evidence[0].value==128);
		CHECK(Compat_Configure(NULL,"1.659.8",NULL,0)!=NULL && CheckOffline(fdShape,sizeof fdShape,&result) &&
			!result.count && result.evidence[0].aux==128);
		CHECK(Compat_SlotFit(file,sizeof file)==1);
	}
	OS_Shutdown();
	if(failures)
		return 1;
	puts("Compatibility analyzer checks passed");
	return 0;
}
