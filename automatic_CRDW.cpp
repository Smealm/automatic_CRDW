// automatic_CRDW - sets CRDW's Mode= before CRDW reads it.
//
// Data\SKSE\Plugins\automatic_CRDW.dll
//
// At load, decide whether the loose files under Data\ changed since CRDW last
// built its cache, then write exactly one line of CRDW.ini:
//   changed     -> Mode=s:CACHE   (CRDW rebuilds the cache)
//   unchanged   -> Mode=s:LOAD    (CRDW loads the existing cache)
//
// Why Preload: SKSE calls SKSEPlugin_Preload for every plugin in one pass before
// it calls SKSEPlugin_Load for any of them (skse64/PluginManager.cpp,
// InstallPlugins). Doing the work there means CRDW.ini is already correct when
// CRDW's own Load runs, no matter what order the files are enumerated in. If a
// future SKSE stops calling Preload, the Load export does the same work instead.
//
// This plugin touches no game memory, resolves no addresses and uses no SKSE
// interface, so it is marked version-independent.

#include "cwj_core.h"
#include "skse_api.h"

namespace {

constexpr const char* kPluginName = "automatic_CRDW";
constexpr UInt32 kPluginVersion = 1;

bool g_ran = false;

// Directory holding the running game executable -> "<game>\Data".
std::wstring GameDataDir() {
    wchar_t exe[MAX_PATH * 2] = L"";
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) return std::wstring();
    std::wstring path(exe, n);
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    return path.substr(0, slash) + L"\\Data";
}

void DoWork(const char* phase) {
    if (g_ran) return;
    g_ran = true;

    const std::wstring dataDir = GameDataDir();
    if (dataDir.empty()) return;

    cwj::Config cfg;
    cfg.dataDir = dataDir;
    cfg.iniPath = dataDir + L"\\SKSE\\Plugins\\CRDW.ini";
    cfg.statePath = dataDir + L"\\SKSE\\Plugins\\CRDW.usnstate";
    cfg.writeIni = true;
    cfg.verbose = true;

    cwj::Log log;
    log.console = false;
    log.OpenAppend(dataDir + L"\\SKSE\\Plugins\\automatic_CRDW.log");

    SYSTEMTIME st{};
    GetLocalTime(&st);
    log.P(L"\n=== %04u-%02u-%02u %02u:%02u:%02u  %hs ===\n", st.wYear, st.wMonth,
          st.wDay, st.wHour, st.wMinute, st.wSecond, kPluginName);
    log.P(L"           phase=%hs exe-dir -> Data: %ls\n", phase, dataDir.c_str());

    const cwj::Outcome o = cwj::Run(cfg, log);
    if (!o.decided) {
        log.P(L"           NOT DECIDED (%ls) - CRDW.ini left as it was\n", o.reason.c_str());
    } else {
        log.P(L"           verdict: %ls in %.1f ms (%ls)\n",
              o.rebuild ? L"CACHE (rebuild)" : L"LOAD (reuse)", o.ms, o.reason.c_str());
    }
    log.Close();
}

}  // namespace

extern "C" {

__declspec(dllexport) SKSEPluginVersionData SKSEPlugin_Version = {
    SKSEPluginVersionData::kVersion,
    kPluginVersion,
    "automatic_CRDW",
    "",
    "",
    SKSEPluginVersionData::kVersionIndependentEx_NoStructUse,   // uses no game structures
    SKSEPluginVersionData::kVersionIndependent_Signatures,      // resolves no addresses
    { CWJ_RUNTIME_1_6_1170, 0 },
    0,
};

__declspec(dllexport) bool SKSEPlugin_Preload(const SKSEInterface*) {
    __try {
        DoWork("preload");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ran = true;   // never take the game down over this
    }
    return true;
}

__declspec(dllexport) bool SKSEPlugin_Load(const SKSEInterface*) {
    __try {
        DoWork("load");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ran = true;
    }
    return true;
}

}  // extern "C"

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
