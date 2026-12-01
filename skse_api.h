#pragma once
// The only pieces of the SKSE plugin ABI this plugin needs, copied verbatim from
// skse64-2.2.8/skse64/PluginAPI.h (the tarball shipped next to the game exe).
// Layouts are fixed by SKSE's ABI contract, so copying them beats dragging in the
// whole SKSE build environment for a plugin that touches no game memory at all.

#include <cstdint>

using UInt32 = std::uint32_t;

struct PluginInfo {
    enum { kInfoVersion = 1 };
    UInt32 infoVersion;
    const char* name;
    UInt32 version;
};

struct SKSEInterface {
    UInt32 skseVersion;
    UInt32 runtimeVersion;
    UInt32 editorVersion;
    UInt32 isEditor;
    void* (*QueryInterface)(UInt32 id);
    UInt32 (*GetPluginHandle)(void);
    UInt32 (*GetReleaseIndex)(void);
    const PluginInfo* (*GetPluginInfo)(const char* name);
};

struct SKSEPluginVersionData {
    enum { kVersion = 1 };

    enum {
        kVersionIndependent_AddressLibraryPostAE = 1 << 0,
        kVersionIndependent_Signatures = 1 << 1,
        kVersionIndependent_StructsPost629 = 1 << 2,
    };

    enum {
        kVersionIndependentEx_NoStructUse = 1 << 0,
    };

    UInt32 dataVersion;
    UInt32 pluginVersion;
    char name[256];
    char author[256];
    char supportEmail[252];

    UInt32 versionIndependenceEx;
    UInt32 versionIndependence;
    UInt32 compatibleVersions[16];

    UInt32 seVersionRequired;
};

// RUNTIME_VERSION_1_6_1170 from skse64_common/skse_version.h (0x01064920).
#define CWJ_RUNTIME_1_6_1170 0x01064920u
