#include "tempfiles.h"
#include "png.h"
#include <shlobj.h>
#include <rpc.h>
#include <algorithm>

namespace tempfiles {

struct Rec { std::wstring path; uint64_t size; ULONGLONG retainUntil; bool inDrag; };

static std::wstring g_dir;
static std::map<std::wstring, Rec> g_recs;       // path -> record (this process)
static unsigned g_retentionSec = 30 * 60;        // plan: start with 30 minutes
static uint64_t g_capBytes = 64ull * 1024 * 1024;

static ULONGLONG NowMs() { return GetTickCount64(); }

static std::wstring ResolveDir() {
    wchar_t base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base)))
        return L"";
    std::wstring d = std::wstring(base) + L"\\ClipDock";
    if (!CreateDirectoryW(d.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return L"";
    d += L"\\tmp";
    if (!CreateDirectoryW(d.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return L"";
    return d;
}

std::vector<std::wstring> ListFiles() {
    std::vector<std::wstring> v;
    if (g_dir.empty()) return v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_dir + L"\\cd-*.png").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back(fd.cFileName); }
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return v;
}

static ULONGLONG FileAgeMs(const wchar_t* path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &d)) return ~0ull;
    FILETIME now; GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a{d.ftLastWriteTime.dwLowDateTime, d.ftLastWriteTime.dwHighDateTime};
    ULARGE_INTEGER b{now.dwLowDateTime, now.dwHighDateTime};
    return b.QuadPart > a.QuadPart ? (b.QuadPart - a.QuadPart) / 10000ull : 0;
}

static bool MissingFile() {
    const DWORD err = GetLastError();
    return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

static uint64_t FileBytes(const WIN32_FILE_ATTRIBUTE_DATA& d) {
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

void Init() {
    g_dir = ResolveDir();
    if (g_dir.empty()) return;
    // startup sweep: leftover files older than the retention window are residue from
    // a crash or an expired drag; remove them. Newer ones may still be awaited.
    for (auto& name : ListFiles()) {
        std::wstring p = g_dir + L"\\" + name;
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) continue;
        const ULONGLONG age = FileAgeMs(p.c_str());
        const ULONGLONG window = (ULONGLONG)g_retentionSec * 1000ull;
        const ULONGLONG remaining = age >= window ? 0 : window - age;
        g_recs[p] = Rec{p, FileBytes(d), NowMs() + remaining, false};
    }
    Sweep();
}

const std::wstring& Dir() { return g_dir; }

void SetRetentionSecondsForTest(unsigned sec) { g_retentionSec = sec; }
void SetCapForTest(uint64_t bytes) { g_capBytes = bytes; }
void SetDirForTest(const std::wstring& dir) { g_dir = dir; }

static std::wstring RandomName() {
    GUID g; CoCreateGuid(&g);
    wchar_t s[40];
    swprintf_s(s, 40, L"cd-%08lX%04X%04X%02X%02X%02X%02X.png",
               g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[6], g.Data4[7]);
    return s;
}

std::wstring Materialize(const Item& it) {
    if (g_dir.empty() || !it.isImage) return L"";
    for (int attempt = 0; attempt < 3; attempt++) {
        std::wstring path = g_dir + L"\\" + RandomName();
        if (PngEncodeToFile(path.c_str(), it.rgba.data(), it.w, it.h)) {
            WIN32_FILE_ATTRIBUTE_DATA d{};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) {
                DeleteFileW(path.c_str());
                return L"";
            }
            uint64_t sz = FileBytes(d);
            EnforceCap();
            if (sz > g_capBytes || TrackedBytes() > g_capBytes - sz) {
                if (!DeleteFileW(path.c_str()) && !MissingFile())
                    g_recs[path] = Rec{path, sz, NowMs() + 60000, false};
                return L"";
            }
            g_recs[path] = Rec{path, sz, 0, false};
            return path;
        }
    }
    return L"";
}

void BeginDrag(const std::wstring& path) {
    auto i = g_recs.find(path);
    if (i != g_recs.end()) i->second.inDrag = true;
}

void EndDrag(const std::wstring& path, DWORD effect) {
    auto i = g_recs.find(path);
    if (i != g_recs.end()) {
        i->second.inDrag = false;
        if (effect == DROPEFFECT_NONE) {
            if (DeleteFileW(path.c_str()) || MissingFile()) g_recs.erase(i);
            else i->second.retainUntil = NowMs() + 60000;
            return;
        }
        i->second.retainUntil = NowMs() + (ULONGLONG)g_retentionSec * 1000ull;
    } else if (effect == DROPEFFECT_NONE) {
        DeleteFileW(path.c_str());
    }
}

void Sweep() {
    ULONGLONG now = NowMs();
    for (auto i = g_recs.begin(); i != g_recs.end();) {
        Rec& r = i->second;
        if (!r.inDrag && r.retainUntil != 0 && now >= r.retainUntil) {
            if (DeleteFileW(r.path.c_str()) || MissingFile()) { i = g_recs.erase(i); continue; }
            r.retainUntil = now + 60000; // busy (AV scan etc.): retry in a minute
        }
        ++i;
    }
}

void CleanAll() {
    for (auto i = g_recs.begin(); i != g_recs.end();) {
        if (!i->second.inDrag) {
            if (DeleteFileW(i->second.path.c_str()) || MissingFile()) { i = g_recs.erase(i); continue; }
            i->second.retainUntil = NowMs() + 60000;
        }
        ++i;
    }
    Sweep();
}

size_t TrackedBytes() {
    size_t n = 0;
    for (auto& kv : g_recs) n += (size_t)kv.second.size;
    return n;
}

void EnforceCap() {
    // Free expired files before admitting a new one. Never remove a live drop
    // to make room for another; reject the new drop instead.
    Sweep();
}

} // namespace tempfiles
