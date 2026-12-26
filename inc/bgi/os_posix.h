/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * os_posix.h - helpers shared by the files of the POSIX back end
 *              (src/os/posix/, *.c): the path and character conversions
 *              (sjis.c, paths.c), the configuration directory, the close
 *              request of the signal handler, and the antialiased text
 *              the back end's own windows draw with (font.c).  Nothing
 *              above the OS layer includes this.
 */
#ifndef BGI_OS_POSIX_H_
#define BGI_OS_POSIX_H_

#include "bgi/common.h"

#ifdef BGI_ANDROID
int OsAndroid_ApplyCapabilities(void);
#endif

// Shift-JIS Windows path -> UTF-8 POSIX path (drive letter = game directory, case-insensitive match of each component)
void OsPosix_Path(const char* win, char* out, size_t n);
void OsPosix_ReadPath(const char* win, char* out, size_t n);
int OsPosix_SetPatchDirectory(const char* native);
int OsPosix_PatchPath(const char* native, char* out, size_t n, int localize);
int OsPosix_SetDataDirectory(const char* native);
int OsPosix_DataPath(const char* native, char* out, size_t n, int localize);
int OsPosix_BaseHidden(const char* native);
int OsPosix_WritePath(const char* win, char* out, size_t n, int createParents);
int OsPosix_HasDataDirectory(void);
int OsPosix_MountDisc(const char* native); // NULL unmounts
void OsPosix_ClearDiscCache(void);
int OsPosix_DiscMounted(void);
typedef struct DiscInflated OsDiscRead_t;
/* Report an existing loose path or container entry, and optionally start
 * inflating its compressed data. Reads still resolve the path normally. */
int OsPosix_PrepareDiscPath(const char* path, OsDiscRead_t** pending);
int OsPosix_DiscReadReady(OsDiscRead_t* pending);
void OsPosix_ReleaseDiscRead(OsDiscRead_t* pending);
void OsPosix_LogDiscReads(void);
int OsPosix_SetArchiveLanguage(const char* language);
const char* OsPosix_LocalizedArchive(const char* path, char* out, size_t n);
void OsPosix_ArchiveLogicalName(const char* name, char* out, size_t n);
// 1 when `name` is a localized script archive (system.cn.arc and its kin): a
// container whose wrapper holds only such a pair still marks the game root
int OsPosix_IsLocalizedSystemArc(const char* name);
// Shift-JIS text -> UTF-8 (window titles, dialog labels, font lookups); NUL-terminated into out (n bytes)
void OsPosix_SjisToUtf8(const char* sjis, char* out, size_t n);
// one two-byte Shift-JIS code -> Unicode (0xfffd when unmapped)
uint32_t OsPosix_SjisChar(uint16_t code);
// one code point -> Shift-JIS bytes in out[]; the count (1 or 2), 0 when CP932 has no code for it
int OsPosix_UnicodeToSjis(uint32_t cp, char out[2]);
// ~/.config/bgi (created by OS_Init): the registry file and the instance lock files live there
const char* OsPosix_ConfigDir(void);
// UTF-8 family override for translation font hooks; empty restores script choice.
void OsPosix_SetFontFamily(const char* family);
#ifdef BGI_ANDROID
int OsPosix_MissingGlyphs(const char* family, uint32_t* codePoints, int count);
#endif
// SIGTERM / SIGINT (process.c) -> the window's close request (window.c)
void OsPosix_RequestClose(void);

/* antialiased text for the back end's own windows (font.c): draw into a
 * 32-bit 0x00RRGGBB buffer (pitch in pixels), measure, the UI font */
struct OsFont;
// draw `sjis` with its cell top-left at (x, y), blended with `rgb`, clipped to w x h; the pen position after it
int OsPosix_FontDraw(struct OsFont* f, uint32_t* dst, int pitch, int w, int h, int x, int y, const char* sjis, uint32_t rgb);
int OsPosix_FontTextWidth(struct OsFont* f, const char* sjis, int bytes); // the advance in pixels of the first `bytes` bytes (< 0: all)
int OsPosix_FontDrawEdit(struct OsFont* f, uint32_t* dst, int pitch, int w, int h, int x, int y, const char* text, uint32_t rgb);
int OsPosix_FontEditWidth(struct OsFont* f, const char* text, int bytes);
int OsPosix_FontHeight(struct OsFont* f);                                 // the cell height in pixels
struct OsFont* OsPosix_FontUi(int height);                                // the gothic face at that cell height; OS_FontClose() when done
void OsPosix_FontShutdown(void);                                          // OS_Shutdown: release FreeType / fontconfig when no font is open

#endif // BGI_OS_POSIX_H_
