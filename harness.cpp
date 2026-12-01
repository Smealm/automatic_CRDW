// console host for cwj_core.h - exercises exactly the code the SKSE plugin runs,
// so the detector can be tested unelevated without launching Skyrim.
//
// Usage:
//   cwj_test --data <Data> [--ini <CRDW.ini>] [--state <file>] [--save|--check|--apply]
//            [--verbose]

#include "cwj_core.h"
#include "skse_api.h"   // only for the --dll smoke test

int wmain(int argc, wchar_t** argv) {
    cwj::Config cfg;
    std::wstring logPath, dllPath;
    bool doSave = false, doCheck = false, doApply = false;

    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        auto next = [&]() -> std::wstring { return (i + 1 < argc) ? argv[++i] : std::wstring(); };
        if (a == L"--data") cfg.dataDir = next();
        else if (a == L"--ini") cfg.iniPath = next();
        else if (a == L"--state") cfg.statePath = next();
        else if (a == L"--log") logPath = next();
        else if (a == L"--save") doSave = true;
        else if (a == L"--check") doCheck = true;
        else if (a == L"--apply") doApply = true;
        else if (a == L"--verbose") cfg.verbose = true;
        else if (a == L"--dll") dllPath = next();
        else {
            fputs("cwj_test --data <Data> [--ini f] [--state f] [--log f] "
                  "[--save|--check|--apply] [--verbose]\n"
                  "         cwj_test --dll automatic_CRDW.dll   (load the plugin, call its exports)\n",
                  stderr);
            return 2;
        }
    }

    // Smoke test: load the built plugin the way SKSE does and call both exports.
    if (!dllPath.empty()) {
        HMODULE m = LoadLibraryW(dllPath.c_str());
        if (!m) {
            wprintf(L"cannot load %ls (%lu)\n", dllPath.c_str(), GetLastError());
            return 1;
        }
        auto ver = (const SKSEPluginVersionData*)GetProcAddress(m, "SKSEPlugin_Version");
        auto pre = (bool (*)(const void*))GetProcAddress(m, "SKSEPlugin_Preload");
        auto ld = (bool (*)(const void*))GetProcAddress(m, "SKSEPlugin_Load");
        wprintf(L"SKSEPlugin_Version : %ls (name=%hs ver=%u)\n", ver ? L"present" : L"MISSING",
                ver ? ver->name : "?", ver ? ver->pluginVersion : 0);
        wprintf(L"SKSEPlugin_Preload : %ls\n", pre ? L"present" : L"MISSING");
        wprintf(L"SKSEPlugin_Load    : %ls\n", ld ? L"present" : L"MISSING");
        bool rc1 = pre ? pre(nullptr) : false;
        bool rc2 = ld ? ld(nullptr) : false;
        wprintf(L"calls              : preload=%ls load=%ls\n", rc1 ? L"true" : L"false",
                rc2 ? L"true" : L"false");
        FreeLibrary(m);
        return (ver && pre && ld && rc1 && rc2) ? 0 : 1;
    }
    if (cfg.dataDir.empty()) { fputs("cwj_test: --data is required\n", stderr); return 2; }
    while (!cfg.dataDir.empty() &&
           (cfg.dataDir.back() == L'\\' || cfg.dataDir.back() == L'/'))
        cfg.dataDir.pop_back();

    if (cfg.statePath.empty()) cfg.statePath = cfg.dataDir + L"\\SKSE\\Plugins\\CRDW.usnstate";
    if (cfg.iniPath.empty()) cfg.iniPath = cfg.dataDir + L"\\SKSE\\Plugins\\CRDW.ini";

    cwj::Log log;
    if (!logPath.empty()) log.OpenAppend(logPath);

    if (doSave) {
        const bool ok = cwj::Save(cfg, log);
        log.Close();
        return ok ? 0 : 1;
    }
    if (!doCheck && !doApply) {
        fputs("cwj_test: pick --save, --check or --apply\n", stderr);
        return 2;
    }

    cfg.writeIni = doApply;
    const cwj::Outcome o = cwj::Run(cfg, log);
    log.P(L"verdict: %ls in %.1f ms (%ls)%ls\n",
          !o.decided ? L"NONE" : (o.rebuild ? L"CACHE (rebuild)" : L"LOAD (reuse)"),
          o.ms, o.reason.c_str(),
          o.decided ? (o.iniChanged ? L" [ini updated]" : L" [ini already correct]") : L"");
    log.Close();
    return o.decided ? 0 : 1;
}
