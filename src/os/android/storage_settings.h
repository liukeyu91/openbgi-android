/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_ANDROID_STORAGE_SETTINGS_H
#define BGI_ANDROID_STORAGE_SETTINGS_H

typedef struct {
    char encoding[16], profile[32], archiveLanguage[3];
    int scale;
    char product[64];
} AndroidGameSettings_t;

/* Syntax only: custom profiles may be loaded later by Engine_Main. */
int OsAndroid_ValidateLaunchPlan(const char* profile, const char* encoding,
    const char* language, int upstream);

/* Read the settings of the entry selected by OsAndroid_InitStorage.
 * On Android an immutable launch plan overrides disk settings when present. */
void OsAndroid_ReadGameSettings(AndroidGameSettings_t* settings);

#endif
