// ClipDock - opt-in local history persistence. Original code.
#include "persist.h"
#include "png.h"
#include <algorithm>
#include <shlobj.h>

static PersistConfig g_cfg;
static PersistStat g_stat;
static std::wstring g_dir;       // history dir (empty until Persist_Dir called)
static std::wstring g_customDir;
static bool g_dirReady = false;

// ---------- paths ----------
void Persist_SetDir(const std::wstring& customDir) {
    g_customDir = customDir;
    g_dir = customDir;      // empty customDir -> recomputed to default on next Persist_Dir
    g_dirReady = false;
}
std::wstring Persist_Dir() {
    if (!g_dir.empty()) return g_dir;
    wchar_t base[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base))) return L"";
    g_dir = std::wstring(base) + L"\\ClipDock\\history";
    return g_dir;
}
static bool WriteFileAtomic(const std::wstring& path, const void* data, size_t len);

bool Persist_CheckDir(const std::wstring& dir) {
    if (dir.empty()) return true; // default location
    if (dir.size() < 3 || dir.find(L':') == std::wstring::npos) return false; // need absolute drive path
    if (SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) != ERROR_SUCCESS) {
        DWORD a = GetFileAttributesW(dir.c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return false;
    }
    std::wstring probe = dir + L"\\.clipdock-probe";
    bool ok = WriteFileAtomic(probe, "ok", 2);
    DeleteFileW(probe.c_str());
    return ok;
}
static std::wstring BlobsDir() { return Persist_Dir() + L"\\blobs"; }
static std::wstring IndexPath() { return Persist_Dir() + L"\\index.log"; }
static std::wstring BlobPath(uint64_t id, bool image) {
    wchar_t name[64];
    swprintf(name, 64, L"\\%llu.%ls", (unsigned long long)id, image ? L"png" : L"txt");
    return BlobsDir() + name;
}
static bool EnsureDirs() {
    if (g_dirReady) return true;
    std::wstring d = Persist_Dir();
    if (d.empty()) return false;
    size_t hs = d.find(L"\\history");
    if (hs != std::wstring::npos) CreateDirectoryW(d.substr(0, hs).c_str(), nullptr); // ClipDock
    SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    CreateDirectoryW(BlobsDir().c_str(), nullptr);
    DWORD a = GetFileAttributesW(BlobsDir().c_str());
    g_dirReady = (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY));
    return g_dirReady;
}

// ---------- small utils ----------
static std::string Esc(const std::wstring& s) {
    std::string o;
    for (wchar_t c : s) {
        if (c == L'\\') o += "\\\\";
        else if (c == L'\t') o += "\\t";
        else if (c == L'\n') o += "\\n";
        else if (c == L'\r') o += "\\r";
        else {
            // UTF-16 -> UTF-8
            unsigned u = (unsigned)c;
            if (u < 0x80) o += (char)u;
            else if (u < 0x800) { o += (char)(0xC0 | (u >> 6)); o += (char)(0x80 | (u & 63)); }
            else { o += (char)(0xE0 | (u >> 12)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
        }
    }
    return o;
}
static std::wstring Unesc(const std::string& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\' && i + 1 < s.size()) {
            char n = s[i + 1];
            if (n == '\\') { o += L'\\'; i += 2; continue; }
            if (n == 't') { o += L'\t'; i += 2; continue; }
            if (n == 'n') { o += L'\n'; i += 2; continue; }
            if (n == 'r') { o += L'\r'; i += 2; continue; }
            o += L'\\'; i++; continue;
        }
        unsigned u; size_t adv;
        if (c < 0x80) { u = c; adv = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { u = ((c & 31) << 6) | (s[i + 1] & 63); adv = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) { u = ((c & 15) << 12) | ((s[i + 1] & 63) << 6) | (s[i + 2] & 63); adv = 3; }
        else { u = c; adv = 1; }
        o += (wchar_t)u; i += adv;
    }
    return o;
}
static bool WriteFileAtomic(const std::wstring& path, const void* data, size_t len) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    bool ok = len == 0 || (WriteFile(h, data, (DWORD)len, &wr, nullptr) && wr == len);
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
static bool AppendLine(const std::string& line) {
    HANDLE h = CreateFileW(IndexPath().c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    bool ok = WriteFile(h, line.data(), (DWORD)line.size(), &wr, nullptr) && wr == line.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}
// free bytes on the history volume; false when unknown
static bool FreeBytes(uint64_t& out) {
    wchar_t vol[MAX_PATH]{};
    std::wstring d = Persist_Dir();
    if (d.empty() || !GetVolumePathNameW(d.c_str(), vol, MAX_PATH)) return false;
    ULARGE_INTEGER freeBytes{};
    if (!GetDiskFreeSpaceExW(vol, &freeBytes, nullptr, nullptr)) return false;
    out = freeBytes.QuadPart;
    return true;
}

// ---------- index scan ----------
struct MetaLine {
    uint64_t id = 0;
    wchar_t type = 0;           // T / I / F
    uint64_t created = 0;       // FILETIME utc
    uint64_t hash = 0;
    int w = 0, h = 0;
    uint64_t fileSize = 0;
    std::wstring payload;       // preview or file path
};
// Parse whole index once. live = entries minus tombstones, oldest-first.
static bool ScanIndex(std::vector<MetaLine>& liveOldestFirst) {
    std::vector<MetaLine> all;
    std::vector<uint64_t> tombs;
    HANDLE h = CreateFileW(IndexPath().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { liveOldestFirst.clear(); return true; } // no index yet
    std::string buf;
    char chunk[8192]; DWORD rd;
    while (ReadFile(h, chunk, sizeof(chunk), &rd, nullptr) && rd) buf.append(chunk, rd);
    CloseHandle(h);
    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        std::string line = buf.substr(pos, nl == std::string::npos ? nl : nl - pos);
        pos = (nl == std::string::npos) ? buf.size() : nl + 1;
        if (line.empty()) continue;
        std::vector<std::string> f;
        size_t p = 0;
        while (true) { size_t t = line.find('\t', p); f.push_back(line.substr(p, t == std::string::npos ? t : t - p)); if (t == std::string::npos) break; p = t + 1; }
        if (f.size() >= 2 && f[0] == "D") {
            tombs.push_back(_strtoui64(f[1].c_str(), nullptr, 10));
        } else if (f.size() >= 9 && f[0] == "A") {
            MetaLine m;
            m.id = _strtoui64(f[1].c_str(), nullptr, 10);
            m.type = f[2].empty() ? 0 : (wchar_t)f[2][0];
            m.created = _strtoui64(f[3].c_str(), nullptr, 16);
            m.hash = _strtoui64(f[4].c_str(), nullptr, 16);
            m.w = atoi(f[5].c_str()); m.h = atoi(f[6].c_str());
            m.fileSize = _strtoui64(f[7].c_str(), nullptr, 10);
            m.payload = Unesc(f[8]);
            all.push_back(std::move(m));
        }
        // malformed line: ignored (never aborts the scan)
    }
    std::vector<MetaLine> live;
    for (auto& m : all) {
        bool dead = std::find(tombs.begin(), tombs.end(), m.id) != tombs.end();
        if (!dead && m.type != L'F') { // blob missing (partial write / evicted) = dead
            std::wstring bp = BlobPath(m.id, m.type == L'I');
            DWORD a = GetFileAttributesW(bp.c_str());
            if (a == INVALID_FILE_ATTRIBUTES) dead = true;
            else if (m.type == L'T' && m.fileSize > 0) { // truncated/garbled text blob = dead
                HANDLE bf = CreateFileW(bp.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (bf == INVALID_HANDLE_VALUE) dead = true;
                else { LARGE_INTEGER sz{}; GetFileSizeEx(bf, &sz); CloseHandle(bf); if ((uint64_t)sz.QuadPart != m.fileSize) dead = true; }
            }
        }
        if (!dead && m.type == L'F') { // tombstone check only; original file may be gone but entry lives
        }
        if (!dead) live.push_back(std::move(m));
    }
    liveOldestFirst = std::move(live);
    return true;
}

static Item ToItem(const MetaLine& m) {
    Item it;
    it.id = m.id;
    it.hash = m.hash;
    it.partial = true;
    FILETIME ft{}; ft.dwLowDateTime = (DWORD)m.created; ft.dwHighDateTime = (DWORD)(m.created >> 32);
    SYSTEMTIME utc{}; FileTimeToSystemTime(&ft, &utc);
    SYSTEMTIME local{}; SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    it.localTime = local;
    if (m.type == L'I') { it.isImage = true; it.w = m.w; it.h = m.h; }
    else if (m.type == L'F') { it.isFile = true; it.filePath = m.payload; it.fileSize = m.fileSize; }
    else { it.text = m.payload; }
    return it;
}

// ---------- public API ----------
void Persist_Init(const PersistConfig& cfg) {
    g_cfg = cfg;
    g_stat = PersistStat{};
    Persist_SetDir(cfg.dir);
    if (!cfg.enabled || !EnsureDirs()) return;
    // sweep orphan blobs (no index line references them)
    std::vector<MetaLine> live;
    ScanIndex(live);
    g_stat.liveEntries = live.size();
    WIN32_FIND_DATAW fd{};
    std::wstring pat = BlobsDir() + L"\\*.*";
    HANDLE sh = FindFirstFileW(pat.c_str(), &fd);
    if (sh != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            uint64_t id = _wcstoui64(fd.cFileName, nullptr, 10);
            bool referenced = false;
            for (auto& m : live) if (m.id == id && m.type != L'F') { referenced = true; break; }
            if (!referenced) DeleteFileW((BlobsDir() + L"\\" + fd.cFileName).c_str());
        } while (FindNextFileW(sh, &fd));
        FindClose(sh);
    }
    // compact when the log grew past 4 MiB (tmp+rename, full live set)
    HANDLE h = CreateFileW(IndexPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{}; GetFileSizeEx(h, &sz); CloseHandle(h);
        if (sz.QuadPart > 4ll * 1024 * 1024) {
            std::string out;
            for (auto& m : live) {
                char line[1024];
                std::string payload = Esc(m.payload);
                snprintf(line, sizeof(line), "A\t%llu\t%c\t%llx\t%llx\t%d\t%d\t%llu\t",
                         (unsigned long long)m.id, (char)m.type,
                         (unsigned long long)m.created, (unsigned long long)m.hash,
                         m.w, m.h, (unsigned long long)m.fileSize);
                out += line; out += payload; out += "\n";
            }
            WriteFileAtomic(IndexPath(), out.data(), out.size());
        }
    }
}
const PersistStat& Persist_Stat() { return g_stat; }

bool Persist_HasData() {
    if (!EnsureDirs()) return false;
    DWORD a = GetFileAttributesW(IndexPath().c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    std::vector<MetaLine> live; ScanIndex(live);
    return !live.empty();
}
size_t Persist_LiveCount() {
    std::vector<MetaLine> live; ScanIndex(live);
    g_stat.liveEntries = live.size();
    return live.size();
}

bool Persist_Save(const Item& it) {
    if (!g_cfg.enabled || !EnsureDirs()) return false;
    // reserve: pending blob bytes + 32 MiB headroom
    size_t pending = it.isImage ? (size_t)it.w * it.h / 2 + 4096 : it.text.size() * 2;
    uint64_t freeB = 0;
    if (FreeBytes(freeB) && freeB < pending + 32ull * 1024 * 1024) {
        g_stat.writePaused = true;
        return false; // caller keeps the entry memory-only; notice handled in main
    }
    if (!it.isFile) {
        bool ok;
        if (it.isImage) ok = PngEncodeToFile((BlobPath(it.id, true) + L".tmp").c_str(), it.rgba.data(), it.w, it.h)
                             && MoveFileExW((BlobPath(it.id, true) + L".tmp").c_str(), BlobPath(it.id, true).c_str(),
                                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        else ok = WriteFileAtomic(BlobPath(it.id, false), it.text.data(), it.text.size() * sizeof(wchar_t));
        if (!ok) { g_stat.writePaused = true; return false; }
    }
    FILETIME ft{}; SYSTEMTIME utc = it.localTime; SYSTEMTIME u2{};
    TzSpecificLocalTimeToSystemTime(nullptr, &utc, &u2);
    SystemTimeToFileTime(&u2, &ft);
    uint64_t created = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    std::wstring preview;
    if (!it.isImage && !it.isFile) preview = it.text.substr(0, 120);
    if (it.isFile) preview = it.filePath;
    uint64_t blobLen = it.isFile ? it.fileSize
                     : it.isImage ? (uint64_t)it.rgba.size()
                                  : (uint64_t)it.text.size() * sizeof(wchar_t);
    char head[512];
    snprintf(head, sizeof(head), "A\t%llu\t%c\t%llx\t%llx\t%d\t%d\t%llu\t",
             (unsigned long long)it.id, it.isImage ? 'I' : it.isFile ? 'F' : 'T',
             (unsigned long long)created, (unsigned long long)it.hash,
             it.w, it.h, (unsigned long long)blobLen);
    std::string line = head + Esc(preview) + "\n";
    if (!AppendLine(line)) { // index write failed after blob write: blob is an orphan, swept next start
        g_stat.writePaused = true;
        return false;
    }
    g_stat.liveEntries++;
    g_stat.writePaused = false;
    return true;
}

std::vector<Item> Persist_LoadMeta(uint64_t beforeId, size_t count) {
    std::vector<Item> out;
    std::vector<MetaLine> live;
    if (!ScanIndex(live)) return out;
    // newest-first iteration
    for (auto rit = live.rbegin(); rit != live.rend() && out.size() < count; ++rit) {
        if (beforeId && rit->id >= beforeId) continue;
        out.push_back(ToItem(*rit));
    }
    return out;
}

bool Persist_LoadContent(Item& it) {
    if (it.isFile) return true; // references need no blob
    if (it.isImage) {
        std::vector<uint8_t> px; int w = 0, h = 0;
        if (!PngDecodeFile(BlobPath(it.id, true).c_str(), px, w, h)) return false;
        it.rgba = std::move(px); it.w = w; it.h = h;
    } else {
        HANDLE h = CreateFileW(BlobPath(it.id, false).c_str(), GENERIC_READ, FILE_SHARE_READ,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{}; GetFileSizeEx(h, &sz);
        std::wstring s; s.resize((size_t)sz.QuadPart / 2);
        DWORD rd = 0;
        bool ok = sz.QuadPart == 0 || (ReadFile(h, &s[0], (DWORD)sz.QuadPart, &rd, nullptr) && rd == sz.QuadPart);
        CloseHandle(h);
        if (!ok) return false;
        it.text = std::move(s);
    }
    it.partial = false;
    return true;
}

void Persist_EvictOldest(size_t n) {
    std::vector<MetaLine> live;
    if (!ScanIndex(live)) return;
    size_t done = 0;
    for (auto& m : live) { // oldest-first
        if (done >= n) break;
        if (m.type != L'F') DeleteFileW(BlobPath(m.id, m.type == L'I').c_str());
        char line[64];
        snprintf(line, sizeof(line), "D\t%llu\n", (unsigned long long)m.id);
        AppendLine(line);
        done++;
    }
    g_stat.liveEntries = live.size() > done ? live.size() - done : 0;
}
void Persist_DeleteOne(uint64_t id) {
    DeleteFileW(BlobPath(id, true).c_str());
    DeleteFileW(BlobPath(id, false).c_str());
    char line[64];
    snprintf(line, sizeof(line), "D\t%llu\n", (unsigned long long)id);
    AppendLine(line);
    if (g_stat.liveEntries) g_stat.liveEntries--;
}
size_t Persist_WipeAll() {
    std::vector<MetaLine> live;
    ScanIndex(live);
    size_t n = live.size();
    for (auto& m : live) if (m.type != L'F') DeleteFileW(BlobPath(m.id, m.type == L'I').c_str());
    // truncate the log atomically
    WriteFileAtomic(IndexPath(), "", 0);
    g_stat.liveEntries = 0;
    return n;
}
