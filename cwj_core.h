#pragma once
// cwj_core.h - the CRDW change-journal detector.
//
// Answers one question at launch: are the loose files under Data\ (the
// directories CRDW caches: textures, meshes, interface, music, sound, scripts,
// strings, plus grass) different from when the cache was built?
//   yes -> Mode=s:CACHE   (CRDW rebuilds)
//   no  -> Mode=s:LOAD    (CRDW loads the existing cache)
//
// Proven in bench/: reading the journal unelevated needs a FILE_TRAVERSE volume
// handle plus FSCTL_READ_UNPRIVILEGED_USN_JOURNAL. Its records are USN_RECORD_V3
// with the file name stripped, but names were never used for the decision - only
// (parent FRN, own FRN, reason bits, attributes) - and the 128-bit FRNs join
// exactly to the 64-bit FRNs GetFileInformationByHandle returns.
//
// Fail-closed: any uncertainty means REBUILD. Rebuilding is only an expense;
// reusing a stale cache is the failure that matters, so it never happens by
// accident.
//
// The cost is one journal read (tens of milliseconds). The only time a directory
// walk happens is the very first save, or after the scope map is invalidated.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <cstdint>
#include <cstdarg>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <type_traits>
#include <functional>

#define XXH_INLINE_ALL
#include "xxhash.h"

#ifndef FSCTL_READ_UNPRIVILEGED_USN_JOURNAL
#define FSCTL_READ_UNPRIVILEGED_USN_JOURNAL \
    CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 0xEA, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif
#ifndef FILE_TRAVERSE
#define FILE_TRAVERSE 0x0020
#endif

namespace cwj {

// ---------------------------------------------------------------------------
// logging
// ---------------------------------------------------------------------------
struct Log {
    FILE* f = nullptr;
    bool console = true;

    void OpenAppend(const std::wstring& path) {
        f = _wfopen(path.c_str(), L"ab");
        if (f) {
            // keep the log from growing without bound across launches
            _fseeki64(f, 0, SEEK_END);
            const long long size = _ftelli64(f);
            if (size > (2 << 20)) {
                fclose(f);
                f = _wfopen(path.c_str(), L"wb");
            }
        }
    }
    void Close() {
        if (f) { fclose(f); f = nullptr; }
    }
    void P(const wchar_t* fmt, ...) {
        wchar_t buf[4096];
        va_list ap;
        va_start(ap, fmt);
        vswprintf(buf, 4096, fmt, ap);
        va_end(ap);
        if (f) {
            char utf8[8192];
            const int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, utf8, sizeof utf8 - 1,
                                              nullptr, nullptr);
            if (n > 1) {
                fwrite(utf8, 1, size_t(n - 1), f);
                fflush(f);
            }
        }
        if (console) fputws(buf, stdout);
    }
};

static inline const char* Err(DWORD e) {
    static char buf[192];
    buf[0] = 0;
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e,
                   MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buf, sizeof buf - 1, nullptr);
    for (char* p = buf; *p; ++p)
        if (*p == '\r' || *p == '\n') *p = 0;
    return buf[0] ? buf : "?";
}

static inline double Now() {
    static LARGE_INTEGER f = [] {
        LARGE_INTEGER v{};
        QueryPerformanceFrequency(&v);
        return v;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

static inline std::wstring LongPath(const std::wstring& in) {
    // \\?\ paths refuse mixed separators, so normalise before prefixing.
    std::wstring p = in;
    for (auto& c : p) if (c == L'/') c = L'\\';
    if (p.size() > 4 && p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\')
        return p;
    if (p.size() >= 2 && p[1] == L':') return L"\\\\?\\" + p;
    return p;
}

// ---------------------------------------------------------------------------
// journal wire structures
// ---------------------------------------------------------------------------
#pragma pack(push, 1)
struct UsnJournalDataV0 {
    uint64_t JournalId;
    int64_t FirstUsn, NextUsn, LowestValidUsn, MaxUsn;
    uint64_t MaximumSize, AllocationDelta;
};
struct ReadUsnV0 {
    int64_t StartUsn;
    uint32_t ReasonMask, ReturnOnlyOnClose;
    uint64_t Timeout, BytesToWaitFor, JournalId;
};
struct ReadUsnV1 {
    int64_t StartUsn;
    uint32_t ReasonMask, ReturnOnlyOnClose;
    uint64_t Timeout, BytesToWaitFor, JournalId;
    uint16_t MinMajor, MaxMajor;
    uint32_t pad;
};
struct RecV2 {
    uint32_t RecordLength;
    uint16_t MajorVersion, MinorVersion;
    uint64_t Frn, Parent;
    int64_t Usn, TimeStamp;
    uint32_t Reason, SourceInfo, SecurityId, FileAttributes;
    uint16_t FileNameLength, FileNameOffset;
};
struct RecV3 {
    uint32_t RecordLength;
    uint16_t MajorVersion, MinorVersion;
    uint64_t FrnLo, FrnHi, ParentLo, ParentHi;
    int64_t Usn, TimeStamp;
    uint32_t Reason, SourceInfo, SecurityId, FileAttributes;
    uint16_t FileNameLength, FileNameOffset;
};
#pragma pack(pop)
static_assert(sizeof(UsnJournalDataV0) == 56, "USN_JOURNAL_DATA_V0");
static_assert(sizeof(ReadUsnV0) == 40, "READ_USN_JOURNAL_DATA_V0");
static_assert(sizeof(ReadUsnV1) == 48, "READ_USN_JOURNAL_DATA_V1");
static_assert(sizeof(RecV2) == 60, "USN_RECORD_V2 fixed part");
static_assert(sizeof(RecV3) == 76, "USN_RECORD_V3 fixed part");

enum : uint32_t {
    R_DATA_OVERWRITE = 0x00000001, R_DATA_EXTEND = 0x00000002, R_DATA_TRUNCATION = 0x00000004,
    R_FILE_CREATE = 0x00000100, R_FILE_DELETE = 0x00000200,
    R_RENAME_OLD = 0x00001000, R_RENAME_NEW = 0x00002000,
    R_BASIC_INFO = 0x00008000, R_HARD_LINK = 0x00010000,
    R_CLOSE = 0x80000000,
};

// CLOSE alone is emitted by every tool that merely opens a file (including
// antivirus and the game itself). Treating that as a change would make the
// detector useless, so it and metadata-only noise are masked out.
static inline uint32_t MeaningfulReason(uint32_t r) {
    return r & ~(R_CLOSE | R_BASIC_INFO | R_HARD_LINK);
}

// One parsed record, independent of which version produced it.
struct Rec {
    uint64_t frn = 0;
    uint64_t parent = 0;
    int64_t usn = 0;
    uint32_t reason = 0;
    uint32_t attrs = 0;
    const wchar_t* name = nullptr;   // may be empty (unprivileged records strip names)
    uint16_t nameChars = 0;
};

// ---------------------------------------------------------------------------
// volume + journal access
// ---------------------------------------------------------------------------
enum class JMode { Unprivileged, Privileged };

struct Volume {
    std::wstring device;
    std::wstring root;
    DWORD serial = 0;
    HANDLE h = INVALID_HANDLE_VALUE;
    JMode mode = JMode::Unprivileged;
};

static inline bool GetVolumeForPath(const std::wstring& path, Volume& v, std::wstring& err) {
    wchar_t root[MAX_PATH] = L"";
    // Not the \\?\ form: GetVolumePathName echoes that prefix back, which would
    // leave us with a malformed device name.
    if (!GetVolumePathNameW(path.c_str(), root, MAX_PATH)) {
        err = L"GetVolumePathName failed";
        return false;
    }
    v.root = root;
    v.device = L"\\\\.\\";
    v.device += root[0];
    v.device += L":";

    wchar_t fs[MAX_PATH] = L"";
    DWORD maxLen = 0, flags = 0;
    if (!GetVolumeInformationW(root, nullptr, 0, &v.serial, &maxLen, &flags, fs, MAX_PATH)) {
        err = L"GetVolumeInformation failed";
        return false;
    }
    if (_wcsicmp(fs, L"NTFS") != 0 && _wcsicmp(fs, L"ReFS") != 0) {
        err = L"volume is not NTFS";
        return false;
    }
    return true;
}

// FILE_TRAVERSE first: it is the access mask a normal user already has on a
// volume, and it is enough for both FSCTL_QUERY_USN_JOURNAL and
// FSCTL_READ_UNPRIVILEGED_USN_JOURNAL. GENERIC_READ (admin only) stays as a
// fallback so the plugin still works when launched elevated.
static inline bool OpenVolume(Volume& v) {
    v.h = CreateFileW(v.device.c_str(), FILE_TRAVERSE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                      OPEN_EXISTING, 0, nullptr);
    if (v.h != INVALID_HANDLE_VALUE) {
        v.mode = JMode::Unprivileged;
        return true;
    }
    v.h = CreateFileW(v.device.c_str(), GENERIC_READ,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                      OPEN_EXISTING, 0, nullptr);
    if (v.h != INVALID_HANDLE_VALUE) {
        v.mode = JMode::Privileged;
        return true;
    }
    return false;
}

static inline bool QueryJournal(const Volume& v, UsnJournalDataV0& jd, DWORD& e) {
    DWORD got = 0;
    if (DeviceIoControl(v.h, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &jd, sizeof jd, &got, nullptr))
        return true;
    e = GetLastError();
    return false;
}

// True if a plausible USN_RECORD chain starts at `off`.
static inline bool ChainLooksValid(const char* buf, DWORD bytes, size_t off) {
    if (off + sizeof(RecV2) > bytes) return false;
    uint32_t len = 0;
    uint16_t major = 0;
    memcpy(&len, buf + off, 4);
    memcpy(&major, buf + off + 4, 2);
    if (len < sizeof(RecV2) || off + len > bytes) return false;
    if (major < 2 || major > 4) return false;
    return true;
}

static inline bool ParseRec(const char* p, size_t avail, Rec& r) {
    if (avail < 8) return false;
    uint32_t len = 0;
    uint16_t major = 0;
    memcpy(&len, p, 4);
    memcpy(&major, p + 4, 2);
    if (len < 8 || len > avail) return false;

    if (major >= 3) {
        if (len < sizeof(RecV3)) return false;
        RecV3 v3{};
        memcpy(&v3, p, sizeof v3);
        // The high half of a FILE_ID_128 is zero on NTFS; if it ever is not, the
        // 64-bit join to the scope map would be wrong, so refuse the record.
        if (v3.FrnHi != 0 || v3.ParentHi != 0) return false;
        r.frn = v3.FrnLo;
        r.parent = v3.ParentLo;
        r.usn = v3.Usn;
        r.reason = v3.Reason;
        r.attrs = v3.FileAttributes;
        r.nameChars = uint16_t(v3.FileNameLength / sizeof(wchar_t));
        if (v3.FileNameLength && v3.FileNameOffset + v3.FileNameLength <= len)
            r.name = reinterpret_cast<const wchar_t*>(p + v3.FileNameOffset);
        else
            r.nameChars = 0;
        return true;
    }
    if (len < sizeof(RecV2)) return false;
    RecV2 v2{};
    memcpy(&v2, p, sizeof v2);
    r.frn = v2.Frn;
    r.parent = v2.Parent;
    r.usn = v2.Usn;
    r.reason = v2.Reason;
    r.attrs = v2.FileAttributes;
    r.nameChars = uint16_t(v2.FileNameLength / sizeof(wchar_t));
    if (v2.FileNameLength && v2.FileNameOffset + v2.FileNameLength <= len)
        r.name = reinterpret_cast<const wchar_t*>(p + v2.FileNameOffset);
    else
        r.nameChars = 0;
    return true;
}

struct DeltaStats {
    bool ok = false;
    DWORD err = 0;
    int64_t endUsn = 0;
    uint64_t records = 0, bytesRead = 0, badRecords = 0;
    double secs = 0;
    const wchar_t* note = L"";
};

// Read every record newer than startUsn.
static inline DeltaStats ReadJournal(
    const Volume& v, uint64_t journalId, int64_t startUsn,
    const std::function<void(const Rec&)>& onRecord) {
    DeltaStats st{};
    const double t0 = Now();
    std::vector<char> buf(1u << 20);
    int64_t cursor = startUsn;
    int iterations = 0;

    for (;;) {
        if (++iterations > 8192) { st.note = L"iteration cap"; break; }
        DWORD got = 0;
        BOOL ok;
        if (v.mode == JMode::Privileged) {
            ReadUsnV0 in{};
            in.StartUsn = cursor;
            in.ReasonMask = 0xFFFFFFFF;
            in.JournalId = journalId;
            ok = DeviceIoControl(v.h, FSCTL_READ_USN_JOURNAL, &in, sizeof in, buf.data(),
                                 (DWORD)buf.size(), &got, nullptr);
        } else {
            ReadUsnV1 in{};
            in.StartUsn = cursor;
            in.ReasonMask = 0xFFFFFFFF;
            in.JournalId = journalId;
            in.MinMajor = 2;
            in.MaxMajor = 3;
            ok = DeviceIoControl(v.h, FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &in, sizeof in,
                                 buf.data(), (DWORD)buf.size(), &got, nullptr);
        }
        if (!ok) {
            st.err = GetLastError();
            st.note = L"DeviceIoControl failed";
            break;
        }
        if (got < 8) { st.ok = true; st.endUsn = cursor; break; }
        st.bytesRead += got;

        // Both responses start with an 8-byte next-USN; records follow. The
        // documented unprivileged variant prepends a USN_JOURNAL_DATA_V1 block
        // instead, so detect which by looking for a parseable record chain.
        size_t hdr = 0;
        if (ChainLooksValid(buf.data(), got, 8)) hdr = 8;
        else if (ChainLooksValid(buf.data(), got, 64)) hdr = 64;

        if (!hdr) { st.ok = true; st.endUsn = cursor; break; }

        int64_t next = 0;
        memcpy(&next, buf.data() + (hdr == 8 ? 0 : 16), 8);

        size_t off = hdr;
        uint64_t inThis = 0;
        while (off + sizeof(RecV2) <= got) {
            Rec r{};
            if (!ParseRec(buf.data() + off, got - off, r)) {
                ++st.badRecords;
                break;
            }
            onRecord(r);
            ++st.records;
            ++inThis;
            uint32_t len = 0;
            memcpy(&len, buf.data() + off, 4);
            off += len;
        }
        cursor = next;
        st.endUsn = next;
        st.ok = true;
        if (inThis == 0) break;
    }
    st.secs = Now() - t0;
    return st;
}

// ---------------------------------------------------------------------------
// directory scope map: FRN -> path relative to Data
// ---------------------------------------------------------------------------
static inline bool GetDirFrn(const std::wstring& path, uint64_t& frn) {
    HANDLE h = CreateFileW(LongPath(path).c_str(),
                           FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION bi{};
    const bool ok = GetFileInformationByHandle(h, &bi) != 0;
    CloseHandle(h);
    if (!ok) return false;
    frn = (uint64_t(bi.nFileIndexHigh) << 32) | uint64_t(bi.nFileIndexLow);
    return true;
}

struct MapBuildStats {
    uint64_t dirs = 0, opens = 0, unreadable = 0;
    double secs = 0;
};

static inline void BuildMapRec(const std::wstring& abs, const std::wstring& rel,
                               std::unordered_map<uint64_t, std::wstring>& map,
                               MapBuildStats& st) {
    HANDLE h = CreateFileW(LongPath(abs).c_str(),
                           FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) { ++st.unreadable; return; }
    ++st.opens;

    std::vector<char> buf(64 * 1024);
    std::vector<std::pair<uint64_t, std::wstring>> subdirs;

    FILE_INFO_BY_HANDLE_CLASS cls = FileIdBothDirectoryRestartInfo;
    for (;;) {
        if (!GetFileInformationByHandleEx(h, cls, buf.data(), (DWORD)buf.size())) {
            if (GetLastError() != ERROR_NO_MORE_FILES) ++st.unreadable;
            break;
        }
        cls = FileIdBothDirectoryInfo;
        size_t off = 0;
        bool sawEnd = false;
        for (;;) {
            auto* info = reinterpret_cast<FILE_ID_BOTH_DIR_INFO*>(buf.data() + off);
            if (info->FileNameLength == 0 && info->NextEntryOffset == 0) { sawEnd = true; break; }
            const size_t nameChars = info->FileNameLength / sizeof(wchar_t);
            if (nameChars && !(nameChars == 1 && info->FileName[0] == L'.') &&
                !(nameChars == 2 && info->FileName[0] == L'.' && info->FileName[1] == L'.')) {
                const bool isDir = (info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const bool isLink = (info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                if (isDir && !isLink)
                    subdirs.emplace_back(uint64_t(info->FileId.QuadPart),
                                         std::wstring(info->FileName, nameChars));
            }
            if (info->NextEntryOffset == 0) break;
            off += info->NextEntryOffset;
        }
        if (sawEnd) break;
    }
    CloseHandle(h);

    for (auto& sd : subdirs) {
        const std::wstring childRel = rel + L"\\" + sd.second;
        map[sd.first] = childRel;
        ++st.dirs;
        BuildMapRec(abs + L"\\" + sd.second, childRel, map, st);
    }
}

// ---------------------------------------------------------------------------
// state file (CWJ1, byte-compatible with bench/usncheck.cpp)
// ---------------------------------------------------------------------------
static const uint32_t kMagic = 0x314A5743;   // 'CWJ1'
static const uint32_t kVersion = 1;

static const wchar_t* kRoots[] = {
    L"textures", L"meshes", L"interface", L"music", L"sound", L"scripts", L"strings", L"grass",
};

struct State {
    uint64_t volumeSerial = 0;
    uint64_t journalId = 0;
    int64_t watermark = 0;
    std::wstring dataDir;
    std::vector<std::wstring> roots;
    std::vector<uint64_t> rootFrns;
    std::vector<std::pair<uint64_t, std::wstring>> map;
    double buildSecs = 0;
    uint64_t dirCount = 0;
};

template <class T>
static inline void Put(std::vector<char>& b, const T& v) {
    static_assert(std::is_trivially_copyable_v<T>, "POD");
    b.insert(b.end(), reinterpret_cast<const char*>(&v),
             reinterpret_cast<const char*>(&v) + sizeof v);
}
static inline void PutStr(std::vector<char>& b, const std::wstring& s) {
    Put<uint32_t>(b, uint32_t(s.size()));
    if (!s.empty())
        b.insert(b.end(), reinterpret_cast<const char*>(s.data()),
                 reinterpret_cast<const char*>(s.data()) + s.size() * sizeof(wchar_t));
}
template <class T>
static inline bool Get(const std::vector<char>& b, size_t& off, T& v) {
    if (off + sizeof v > b.size()) return false;
    memcpy(&v, b.data() + off, sizeof v);
    off += sizeof v;
    return true;
}
static inline bool GetStr(const std::vector<char>& b, size_t& off, std::wstring& s) {
    uint32_t n = 0;
    if (!Get(b, off, n)) return false;
    if (off + size_t(n) * sizeof(wchar_t) > b.size()) return false;
    s.assign(reinterpret_cast<const wchar_t*>(b.data() + off), n);
    off += size_t(n) * sizeof(wchar_t);
    return true;
}

static inline bool ReadAllBytes(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(LongPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    if (size.QuadPart > (64 << 20)) { CloseHandle(h); return false; }
    out.resize(size_t(size.QuadPart));
    DWORD got = 0;
    const bool ok = out.empty() ||
                    (ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size());
    CloseHandle(h);
    return ok;
}

static inline bool WriteAllBytesReplace(const std::wstring& path, const std::string& data,
                                        const std::wstring& tmpSuffix) {
    const std::wstring tmp = path + tmpSuffix;
    HANDLE h = CreateFileW(LongPath(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &wrote,
                                               nullptr) && wrote == data.size());
    CloseHandle(h);
    if (!ok) return false;
    return MoveFileExW(LongPath(tmp).c_str(), LongPath(path).c_str(),
                       MOVEFILE_REPLACE_EXISTING) != 0;
}

static inline bool SaveState(const std::wstring& path, const State& s) {
    std::vector<char> b;
    Put<uint32_t>(b, kMagic);
    Put<uint32_t>(b, kVersion);
    Put<uint64_t>(b, s.volumeSerial);
    Put<uint64_t>(b, s.journalId);
    Put<int64_t>(b, s.watermark);
    Put<double>(b, s.buildSecs);
    Put<uint64_t>(b, s.dirCount);
    PutStr(b, s.dataDir);
    Put<uint32_t>(b, uint32_t(s.roots.size()));
    for (auto& r : s.roots) PutStr(b, r);
    for (auto& f : s.rootFrns) Put<uint64_t>(b, f);
    Put<uint32_t>(b, uint32_t(s.map.size()));
    for (auto& kv : s.map) { Put<uint64_t>(b, kv.first); PutStr(b, kv.second); }
    Put<uint64_t>(b, XXH3_64bits(b.data(), b.size()));

    const std::string bytes(b.begin(), b.end());
    return WriteAllBytesReplace(path, bytes, L".tmp");
}

static inline bool LoadState(const std::wstring& path, State& s, std::wstring& err) {
    std::string raw;
    if (!ReadAllBytes(path, raw)) { err = L"no state file"; return false; }
    if (raw.size() < 8) { err = L"state truncated"; return false; }
    std::vector<char> b(raw.begin(), raw.end());

    uint64_t stored = 0;
    memcpy(&stored, b.data() + b.size() - 8, 8);
    if (stored != XXH3_64bits(b.data(), b.size() - 8)) {
        err = L"state checksum mismatch";
        return false;
    }
    size_t off = 0;
    uint32_t magic = 0, ver = 0;
    if (!Get(b, off, magic) || magic != kMagic) { err = L"state magic mismatch"; return false; }
    if (!Get(b, off, ver) || ver != kVersion) { err = L"state version mismatch"; return false; }
    if (!Get(b, off, s.volumeSerial) || !Get(b, off, s.journalId) || !Get(b, off, s.watermark) ||
        !Get(b, off, s.buildSecs) || !Get(b, off, s.dirCount) || !GetStr(b, off, s.dataDir)) {
        err = L"state truncated";
        return false;
    }
    uint32_t n = 0;
    if (!Get(b, off, n) || n > 64) { err = L"state root count bad"; return false; }
    s.roots.resize(n);
    for (auto& r : s.roots) if (!GetStr(b, off, r)) { err = L"state truncated"; return false; }
    s.rootFrns.resize(n);
    for (auto& f : s.rootFrns) if (!Get(b, off, f)) { err = L"state truncated"; return false; }
    if (!Get(b, off, n) || n > 4000000) { err = L"state map count bad"; return false; }
    s.map.resize(n);
    for (auto& kv : s.map)
        if (!Get(b, off, kv.first) || !GetStr(b, off, kv.second)) {
            err = L"state truncated";
            return false;
        }
    return true;
}

// ---------------------------------------------------------------------------
// CRDW.ini - rewrite only the Mode= value, everything else byte for byte
// ---------------------------------------------------------------------------
// Returns false only on real I/O failure. `changed` says whether the text needed
// writing at all, so an already-correct file is never touched (mtime/AV churn).
static inline bool SetIniValue(const std::wstring& iniPath, const std::string& key,
                               const std::string& value, std::string& oldValue, bool& changed,
                               bool& inPlace, std::wstring& err) {
    changed = false;
    inPlace = false;
    std::string text;
    if (!ReadAllBytes(iniPath, text)) { err = L"cannot read " + iniPath; return false; }

    std::string out;
    out.reserve(text.size() + 64);
    size_t pos = 0;
    bool replaced = false;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        const size_t lineEnd = (eol == std::string::npos) ? text.size() : eol + 1;
        std::string line = text.substr(pos, lineEnd - pos);
        std::string trimmed = line;
        while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n' ||
                                    trimmed.back() == ' ' || trimmed.back() == '\t'))
            trimmed.pop_back();
        size_t s = 0;
        while (s < trimmed.size() && (trimmed[s] == ' ' || trimmed[s] == '\t')) ++s;
        const std::string body = trimmed.substr(s);
        if (!replaced && body.size() > key.size() &&
            _strnicmp(body.c_str(), key.c_str(), key.size()) == 0 &&
            (body[key.size()] == '=' || body[key.size()] == ' ')) {
            const size_t eq = body.find('=');
            if (eq != std::string::npos) {
                oldValue = body.substr(eq + 1);
                while (!oldValue.empty() && (oldValue.back() == ' ' || oldValue.back() == '\t'))
                    oldValue.pop_back();
                out += body.substr(0, eq + 1) + value;
                if (lineEnd > 0 && text[lineEnd - 1] == '\n') out += "\r\n";
                replaced = true;
                pos = lineEnd;
                continue;
            }
        }
        out += line;
        pos = lineEnd;
    }
    if (!replaced) {
        if (!out.empty() && out.back() != '\n') out += "\r\n";
        out += key + "=" + value + "\r\n";
    }
    if (out == text) return true;   // already correct - leave the file alone

    changed = true;
    // Write in place first: CRDW.ini is often a hardlink into a Vortex mod
    // folder, and replacing the file would silently detach it.
    HANDLE h = CreateFileW(LongPath(iniPath).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        bool ok = WriteFile(h, out.data(), (DWORD)out.size(), &wrote, nullptr) &&
                  wrote == out.size();
        if (ok) ok = SetEndOfFile(h) != 0;
        CloseHandle(h);
        if (ok) { inPlace = true; return true; }
    }
    if (!WriteAllBytesReplace(iniPath, out, L".cwjtmp")) {
        err = L"cannot write " + iniPath;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// verdict
// ---------------------------------------------------------------------------
struct Config {
    std::wstring dataDir;
    std::wstring iniPath;
    std::wstring statePath;
    bool writeIni = true;
    bool verbose = false;
};

struct Outcome {
    bool decided = false;      // false: could not judge at all (ini left untouched)
    bool rebuild = true;
    bool iniWritten = false;
    bool iniChanged = false;
    bool inPlace = false;
    std::wstring reason;
    double ms = 0;
    uint64_t records = 0, relevant = 0;
};

static inline std::wstring Join(const std::wstring& a, const wchar_t* b) {
    return a + L"\\" + b;
}

// Full scope-map build: the watermark is taken before the walk, so anything that
// changes while we walk shows up as a journal record next launch.
static inline bool BuildScope(const std::wstring& dataDir, const Volume& v,
                              const UsnJournalDataV0& jd, State& s, Log& log) {
    std::unordered_map<uint64_t, std::wstring> map;
    MapBuildStats ms{};
    const double tMap = Now();

    s.roots.clear();
    s.rootFrns.clear();
    for (auto* r : kRoots) {
        const std::wstring abs = Join(dataDir, r);
        const DWORD attr = GetFileAttributesW(LongPath(abs).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) continue;
        uint64_t frn = 0;
        if (!GetDirFrn(abs, frn)) { ++ms.unreadable; continue; }
        map[frn] = r;
        s.roots.push_back(r);
        s.rootFrns.push_back(frn);
        ++ms.dirs;
        BuildMapRec(abs, r, map, ms);
    }
    ms.secs = Now() - tMap;

    s.volumeSerial = v.serial;
    s.journalId = jd.JournalId;
    s.watermark = jd.NextUsn;
    s.dataDir = dataDir;
    s.buildSecs = ms.secs;
    s.dirCount = ms.dirs;
    s.map.assign(map.begin(), map.end());
    std::sort(s.map.begin(), s.map.end());

    log.P(L"           scope map built: %llu dirs, %llu unreadable, %.3fs\n",
          (unsigned long long)ms.dirs, (unsigned long long)ms.unreadable, ms.secs);
    return true;
}

static inline Outcome Run(const Config& cfg, Log& log) {
    Outcome o;
    const double t0 = Now();

    auto finish = [&]() {
        o.ms = (Now() - t0) * 1e3;
        return o;
    };

    const DWORD dataAttr = GetFileAttributesW(LongPath(cfg.dataDir).c_str());
    if (dataAttr == INVALID_FILE_ATTRIBUTES || !(dataAttr & FILE_ATTRIBUTE_DIRECTORY)) {
        o.decided = false;
        o.reason = L"Data directory not found";
        return finish();
    }

    // --- read whatever we know from last time ------------------------------
    State s;
    std::wstring stateErr;
    bool stateOk = LoadState(cfg.statePath, s, stateErr);
    bool needFullScope = !stateOk;
    std::vector<std::wstring> why;

    if (!stateOk) {
        why.push_back(L"state unusable: " + stateErr);
    } else if (s.dataDir != cfg.dataDir) {
        why.push_back(L"state belongs to a different Data directory");
        needFullScope = true;
    }

    // --- volume + journal --------------------------------------------------
    Volume v;
    std::wstring err;
    if (!GetVolumeForPath(cfg.dataDir, v, err)) {
        o.reason = err;
        return finish();     // cannot judge: leave the ini alone
    }
    if (stateOk && v.serial != DWORD(s.volumeSerial)) {
        why.push_back(L"volume serial changed");
        needFullScope = true;
    }
    if (!OpenVolume(v)) {
        why.push_back(L"cannot open the volume");
        needFullScope = true;   // decide on the safe side, below
    }

    UsnJournalDataV0 jd{};
    bool journalOk = false;
    if (v.h != INVALID_HANDLE_VALUE) {
        DWORD qerr = 0;
        journalOk = QueryJournal(v, jd, qerr);
        if (!journalOk) {
            wchar_t b[128];
            swprintf(b, 128, L"journal query failed (%lu)", qerr);
            why.push_back(b);
            needFullScope = true;
        }
    }

    // --- which roots exist right now --------------------------------------
    std::vector<std::wstring> present;
    for (auto* r : kRoots) {
        const std::wstring abs = Join(cfg.dataDir, r);
        const DWORD a = GetFileAttributesW(LongPath(abs).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) present.push_back(r);
    }
    if (stateOk && present != s.roots) {
        why.push_back(L"the set of loose-file folders changed");
        needFullScope = true;
    }

    // --- state sanity: journal identity, watermark, root identity ----------
    int64_t newWatermark = 0;
    if (journalOk) {
        newWatermark = jd.NextUsn;    // taken BEFORE reading, never after
        if (stateOk && s.journalId != jd.JournalId) {
            why.push_back(L"journal was recreated");
            needFullScope = true;
        }
        if (stateOk && (s.watermark < jd.LowestValidUsn || s.watermark < jd.FirstUsn ||
                        s.watermark > jd.NextUsn)) {
            why.push_back(L"watermark is outside the journal window");
            needFullScope = true;
        }
    }
    if (stateOk && !needFullScope) {
        for (size_t i = 0; i < s.roots.size(); ++i) {
            uint64_t frn = 0;
            if (!GetDirFrn(Join(cfg.dataDir, s.roots[i].c_str()), frn) || frn != s.rootFrns[i]) {
                why.push_back(L"root folder was replaced: " + s.roots[i]);
                needFullScope = true;
                break;
            }
        }
    }

    // --- the actual question: did anything in scope change? ----------------
    std::unordered_map<uint64_t, std::wstring> map;
    uint64_t relevant = 0;
    if (stateOk && !needFullScope) {
        map.reserve(s.map.size() * 2);
        for (auto& kv : s.map) map.emplace(kv.first, kv.second);

        auto onRecord = [&](const Rec& r) {
            ++o.records;
            const uint32_t reason = MeaningfulReason(r.reason);
            if (!reason) return;

            const bool parentInScope = map.count(r.parent) != 0;
            const bool selfInScope = map.count(r.frn) != 0;
            const bool isDir = (r.attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;

            // Keep the map current from the stream itself so a rebuild launch
            // never needs a directory walk: new folders are adopted, deleted
            // folders are dropped. Renames keep their FRN, and only FRNs decide
            // scope, so a renamed folder stays correctly in scope.
            if ((reason & R_FILE_CREATE) && isDir && parentInScope && !selfInScope) {
                auto it = map.find(r.parent);
                map.emplace(r.frn, (it == map.end() ? std::wstring(L"?") : it->second) +
                                       L"\\" + std::wstring(r.name ? r.name : L"", r.nameChars));
            } else if ((reason & R_FILE_DELETE) && isDir && selfInScope) {
                map.erase(r.frn);
            }

            if (!parentInScope && !selfInScope) return;

            ++relevant;
            if (cfg.verbose && relevant <= 40) {
                std::wstring path = L"?";
                auto it = map.find(r.parent);
                if (it != map.end()) path = it->second;
                const wchar_t* what = (reason & R_FILE_CREATE) ? L"create"
                                   : (reason & R_FILE_DELETE) ? L"delete"
                                   : (reason & R_RENAME_OLD) ? L"rename-old"
                                   : (reason & R_RENAME_NEW) ? L"rename-new"
                                   : (reason & (R_DATA_OVERWRITE | R_DATA_EXTEND |
                                                R_DATA_TRUNCATION)) ? L"data"
                                   : L"other";
                const std::wstring name(r.name ? r.name : L"", r.nameChars);
                log.P(L"           %ls%ls [%ls]%ls\n", path.c_str(),
                      name.empty() ? L"" : (L"\\" + name).c_str(), what,
                      isDir ? L" (dir)" : L"");
            }
        };

        const DeltaStats ds = ReadJournal(v, s.journalId, s.watermark, onRecord);
        o.records = ds.records;
        if (!ds.ok) {
            wchar_t b[192];
            swprintf(b, 192, L"journal read failed (%lu: %hs)", ds.err, Err(ds.err));
            why.push_back(b);
            needFullScope = true;
        } else if (ds.note[0] && relevant == 0) {
            why.push_back(L"journal read incomplete");
            needFullScope = true;
        }
        if (cfg.verbose)
            log.P(L"           read %llu records (%llu unparsable) in %.3f ms\n",
                  (unsigned long long)ds.records, (unsigned long long)ds.badRecords,
                  ds.secs * 1e3);
    }
    o.relevant = relevant;

    const bool rebuild = needFullScope || relevant > 0;
    o.rebuild = rebuild;
    o.decided = true;

    // --- finish the scope map when we cannot trust the old one -------------
    if (v.h != INVALID_HANDLE_VALUE && journalOk) {
        if (needFullScope) {
            BuildScope(cfg.dataDir, v, jd, s, log);
        } else {
            // keep the incrementally maintained map, advance the watermark
            s.volumeSerial = v.serial;
            s.journalId = jd.JournalId;
            s.watermark = newWatermark;
            s.map.assign(map.begin(), map.end());
            std::sort(s.map.begin(), s.map.end());
            s.dirCount = uint64_t(s.map.size());
            s.dataDir = cfg.dataDir;
        }
    }

    // --- the answer -------------------------------------------------------
    if (!o.reason.empty()) {
        // keep the first specific reason
    } else if (rebuild) {
        wchar_t b[320];
        if (relevant)
            swprintf(b, 320, L"%llu in-scope changes", (unsigned long long)relevant);
        else
            swprintf(b, 320, L"cannot verify: %ls", why.empty() ? L"unknown" : why[0].c_str());
        o.reason = b;
    } else {
        wchar_t b[160];
        swprintf(b, 160, L"no in-scope changes (%llu records ignored)",
                 (unsigned long long)o.records);
        o.reason = b;
    }

    // --- write CRDW.ini ---------------------------------------------------
    const char* want = rebuild ? "s:CACHE" : "s:LOAD";
    if (cfg.writeIni) {
        std::string oldValue;
        bool changed = false, inPlace = false;
        std::wstring ierr;
        if (SetIniValue(cfg.iniPath, "Mode", want, oldValue, changed, inPlace, ierr)) {
            o.iniWritten = true;
            o.iniChanged = changed;
            o.inPlace = inPlace;
            log.P(L"           Mode was %hs, now %hs%ls\n",
                  oldValue.empty() ? "(absent)" : oldValue.c_str(), want,
                  changed ? L"" : L" (already correct, file untouched)");
        } else {
            log.P(L"           cannot rewrite CRDW.ini: %ls\n", ierr.c_str());
            if (v.h != INVALID_HANDLE_VALUE) CloseHandle(v.h);
            // Do not advance the state: the same verdict must be replayed next
            // launch, otherwise the ini would stay wrong until files change again.
            return finish();
        }
    }

    if (v.h != INVALID_HANDLE_VALUE && journalOk) {
        if (!SaveState(cfg.statePath, s))
            log.P(L"           warning: could not save %ls\n", cfg.statePath.c_str());
        else if (cfg.verbose)
            log.P(L"           state saved: watermark %lld, %llu dirs\n",
                  (long long)s.watermark, (unsigned long long)s.dirCount);
    }

    if (v.h != INVALID_HANDLE_VALUE) CloseHandle(v.h);
    return finish();
}

// Explicit (re)build of the state, used by the harness to seed a fresh install.
static inline bool Save(const Config& cfg, Log& log) {
    Volume v;
    std::wstring err;
    if (!GetVolumeForPath(cfg.dataDir, v, err)) { log.P(L"save: %ls\n", err.c_str()); return false; }
    if (!OpenVolume(v)) { log.P(L"save: cannot open %ls\n", v.device.c_str()); return false; }
    UsnJournalDataV0 jd{};
    DWORD qerr = 0;
    if (!QueryJournal(v, jd, qerr)) {
        log.P(L"save: journal query failed (%lu: %hs)\n", qerr, Err(qerr));
        CloseHandle(v.h);
        return false;
    }
    State s;
    const bool ok = BuildScope(cfg.dataDir, v, jd, s, log);
    const bool saved = ok && SaveState(cfg.statePath, s);
    log.P(L"save: volume=%08lx journal=%016llx watermark=%lld window=%.2fMB %ls\n",
          v.serial, (unsigned long long)s.journalId, (long long)s.watermark,
          double(jd.NextUsn - jd.FirstUsn) / 1048576.0, saved ? L"saved" : L"FAILED");
    CloseHandle(v.h);
    return saved;
}

}  // namespace cwj
