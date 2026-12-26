/* SPDX-License-Identifier: GPL-2.0-only */
#include "android_internal.h"
#include "storage_paths.h"
#include "storage_settings.h"
#include "bgi/version.h"
#include "../posix/posix_internal.h"

int OsAndroid_InitPaths(void)
{
    AndroidHost_t* host=gAndroidHost;
    return host && OsAndroid_InitStorage(host->internal,host->external,OsAndroid_Log);
}

int OsAndroid_EngineOptions(char* out,size_t size)
{
    AndroidGameSettings_t settings;
    if(!out || !size) return 0;
    out[0]=0;
    OsAndroid_ReadGameSettings(&settings);
    const char* profile=settings.profile;
    /* Do not consult the built-in table here: Engine_Main loads custom
     * profiles before Engine_DetectVersion strictly selects the requested one. */
    if(!OsAndroid_ValidateLaunchPlan(profile,settings.encoding,settings.archiveLanguage,1)) return 0;
    int explicitProfile=strcmp(profile,"auto")!=0;
    int length=snprintf(out,size,"--text-encoding=%s%s%s%s%s%s%s",settings.encoding,
        explicitProfile?" --engine=":"",explicitProfile?profile:"",
        *settings.archiveLanguage?" --archive-language=":"",settings.archiveLanguage,
        *settings.product?" --productname=":"",settings.product);
    if(length<0 || (size_t)length>=size) {
        out[0]=0;
        return 0;
    }
    OsAndroid_Log(out);
    return 1;
}
