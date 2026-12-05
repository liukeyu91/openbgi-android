/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Real Engine_Main / Engine_Init / Engine_DetectVersion regression, without
 * X11 or an audio device. Link this POSIX-only test with GNU ld wrappers for
 * MainWindow_Create, SetDisplayMode, Sound_Init and VmMain. No boot-policy,
 * file-loading, profile-selection or product-detection function is mocked.
 * VmMain is a boundary observer, not a bytecode interpreter: arbitrary test
 * bytes must never be executed. Each case forks BEFORE OS_Init/worker creation
 * so command-line statics, environment and engine state cannot leak to peers.
 */
#include "bgi/engine.h"
#include "bgi/display.h"
#include "bgi/sound.h"
#include "bgi/version.h"
#include "bgi/vm.h"
#include "bgi/os.h"

#if defined(BGI_POSIX) && !defined(BGI_ANDROID)
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int gFailures, gWindowCalls, gDisplayCalls, gSoundCalls, gVmCalls;

#define CHECK(c) do { if(!(c)) { \
	fprintf(stderr, "launch_policy: FAIL line %d: %s\n", __LINE__, #c); \
	gFailures++; } } while(0)

int __wrap_MainWindow_Create(void)
{
	gWindowCalls++;
	return 1;
}

void __wrap_SetDisplayMode(int sizeIdx, int pixelMode, int fullscreen)
{
	gDisplayCalls++;
	CHECK(sizeIdx == 2 && pixelMode == 1 && fullscreen == 0);
}

int __wrap_Sound_Init(void)
{
	gSoundCalls++;
	return 1;
}

int __wrap_VmMain(void)
{
	gVmCalls++;
	CHECK(gEngineUp == 1);
	return 0;
}

typedef struct BootCase
{
	const char* name;
	const char* options;
	const char* envEngine;
	int bootPresent;
	int result;
	int vmCalls;
	const char* profile;
	const char* product;
	int listOnly;
} BootCase_t;

static const BootCase_t kCases[] = {
	{"list without boot", "--list-engines", NULL, 0, 0, 0, "1.64", "stale-product", 1},
	{"missing boot auto", "", NULL, 0, 1, 0, "1.64", "", 0},
	{"missing boot manual", "--engine=1.616", NULL, 0, 1, 0, "1.64", "", 0},
	{"unknown auto has no fallback", "", NULL, 1, 1, 0, "1.64", "", 0},
	{"unknown forced CLI fails", "--engine=not-a-real-profile", NULL, 1, 1, 0, "1.64", "", 0},
	{"unknown forced environment fails", "", "not-a-real-profile", 1, 1, 0, "1.64", "", 0},
	{"manual unknown product stays empty", "--engine=1.616", NULL, 1, 0, 1, "1.616", "", 0},
	{"environment manual unknown product stays empty", "", "1.616", 1, 0, 1, "1.616", "", 0},
	{"CLI profile overrides environment", "--engine=1.616", "not-a-real-profile", 1, 0, 1, "1.616", "", 0},
	{"explicit product is retained", "--engine=1.616 --productname=ExactTestProduct", NULL, 1, 0, 1, "1.616", "ExactTestProduct", 0},
	{"product alone cannot authorize unknown boot", "--productname=ExactTestProduct", NULL, 1, 1, 0, "1.64", "", 0}
};

static int WriteFixture(const char* path, const char* text)
{
	FILE* f = fopen(path, "wb");
	int ok;
	if(!f)
		return 0;
	ok = fwrite(text, 1, strlen(text), f) == strlen(text);
	return fclose(f) == 0 && ok;
}

static int RunChild(const BootCase_t* test, const char* directory)
{
	char cmd[0x400];
	int result;
	/* A missed wrapper or unexpected blocking initialization cannot hang CI. */
	alarm(30);
	if(chdir(directory) != 0)
		return 1;
	unsetenv("BGI_ENGINE");
	unsetenv("BGI_GAMES");
	unsetenv("BGI_DISC_IMAGE");
	unsetenv("BGI_OPSTAT");
	unsetenv("BGI_LANG");
	setenv("BGI_MSGBOX_STDERR", "1", 1);
	/* Keep OS_Init's configuration writes inside the disposable fixture. */
	setenv("HOME", directory, 1);
	if(mkdir(".config", 0700) != 0 && errno != EEXIST)
		return 1;
	if(test->envEngine)
		setenv("BGI_ENGINE", test->envEngine, 1);
	if(!WriteFixture("games.json", "{\"games\":[]}"))
		return 1;
	if(test->bootPresent && !WriteFixture("ipl._bp", "OpenBGI launch-policy unrecognized synthetic bytes\n"))
		return 1;
	if(!OS_Init())
		return 1;
	CHECK(Engine_SelectProfile("1.64"));
	Engine_SetProductName("stale-product");
	/* A non-default missing filename avoids the interactive game chooser.
	 * The second legacy argument disables the process-wide instance mutex. */
	snprintf(cmd, sizeof cmd, "%s \"Do not use mutex.\" --games=games.json %s",
		test->bootPresent ? "." : "absent._bp", test->options);
	result = Engine_Main(cmd);
	CHECK(result == test->result);
	CHECK(gVmCalls == test->vmCalls);
	/* Loading games.json may reset the inspection/default profile even when
	 * startup is rejected. Fail-closed means no VM invocation and result 1,
	 * not preservation of the profile selected before Engine_Main. */
	if(test->vmCalls || test->listOnly)
		CHECK(gEngine && strcmp(gEngine->name, test->profile) == 0);
	CHECK(strcmp(Engine_ProductName(), test->product) == 0);
	CHECK(gWindowCalls == !test->listOnly);
	CHECK(gDisplayCalls == !test->listOnly);
	CHECK(gSoundCalls == !test->listOnly);
	CHECK(gEngineUp == 0);
	OS_Shutdown();
	return gFailures ? 1 : 0;
}

int main(void)
{
	const char* base = getenv("BGI_TEST_TMP");
	size_t i;
	int failures = 0;
	for(i = 0; i < sizeof kCases / sizeof kCases[0]; i++)
	{
		char directory[0x400], path[0x500];
		pid_t pid;
		int status = 0;
		snprintf(directory, sizeof directory, "%s/bgi-launch-policy-XXXXXX", base ? base : "/tmp");
		if(!mkdtemp(directory))
		{
			perror("launch_policy: mkdtemp");
			return 1;
		}
		fflush(NULL);
		pid = fork();
		if(pid == 0)
		{
			int result = RunChild(&kCases[i], directory);
			fflush(NULL);
			_exit(result);
		}
		if(pid < 0)
		{
			perror("launch_policy: fork");
			failures++;
		}
		else
		{
			pid_t waited;
			do { waited = waitpid(pid, &status, 0); } while(waited < 0 && errno == EINTR);
			if(waited != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
			{
				fprintf(stderr, "launch_policy: FAIL %s (child status %d)\n", kCases[i].name, status);
				failures++;
			}
			else
				printf("launch_policy: PASS %s\n", kCases[i].name);
		}
		/* Delete only known fixture names under the mkdtemp-created directory. */
		snprintf(path, sizeof path, "%s/ipl._bp", directory); remove(path);
		snprintf(path, sizeof path, "%s/games.json", directory); remove(path);
		snprintf(path, sizeof path, "%s/.config/bgi/registry.txt", directory); remove(path);
		snprintf(path, sizeof path, "%s/.config/bgi", directory); rmdir(path);
		snprintf(path, sizeof path, "%s/.config", directory); rmdir(path);
		rmdir(directory);
	}
	return failures ? 1 : 0;
}
#else
int main(void)
{
	fprintf(stderr, "launch_policy: requires the POSIX fork/wrap test target\n");
	return 1;
}
#endif
