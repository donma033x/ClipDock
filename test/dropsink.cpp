// ClipDock DropSink - test drop target that mimics a browser upload zone:
// accepts CF_HDROP, reads the file (optionally after a delay, like an upload
// started later), decodes it via WIC, and verifies decodable PNG bytes.
// Usage: DropSink.exe [--delay-ms N] [--log path]
#include "../src/common.h"
#include "../src/png.h"
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <vector>
#include <map>

static HWND g_hwnd;
static int g_delayMs = 0;
static std::wstring g_logPath = L"dropsink-log.txt";
static std::wstring g_status = L"Waiting for a file drop...";
static void Log(const wchar_t* fmt, ...);
struct Pending { std::vector<std::wstring> paths; };
static std::map<UINT_PTR, Pending> g_pending;
static UINT_PTR g_nextTimer = 1;

static void VerifyDroppedFiles(const std::vector<std::wstring>& paths) {
    for (const auto& path : paths) {
        std::vector<uint8_t> px; int w, h;
        if (!PngDecodeFile(path.c_str(), px, w, h)) {
            Log(L"DROP decode failed: %s", path.c_str());
            g_status = L"FAIL: missing or undecodable PNG";
            continue;
        }
        uint64_t hash = FnvaHash(px.data(), px.size());
        Log(L"DROP ok: %s %dx%d bytes=%zu hash=%016llX delay=%dms",
            path.c_str(), w, h, px.size(), (unsigned long long)hash, g_delayMs);
        wchar_t b[256];
        swprintf_s(b, 256, L"Decoded PNG: %d x %d\nhash=%016llX\nRead delay: %d ms", w, h,
            (unsigned long long)hash, g_delayMs);
        g_status = b;
    }
    InvalidateRect(g_hwnd, nullptr, TRUE);
}

static void Log(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap; va_start(ap, fmt);
    _vsnwprintf(buf, 1023, fmt, ap);
    va_end(ap);
    buf[1023] = 0;
    HANDLE f = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, 0, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        SetFilePointer(f, 0, nullptr, FILE_END);
        DWORD wr;
        std::string line;
        for (const wchar_t* p = buf; *p; p++) {
            // log is ASCII-safe (paths/hashes); non-ASCII becomes '?'
            line += (*p < 128) ? (char)*p : '?';
        }
        line += "\r\n";
        WriteFile(f, line.data(), (DWORD)line.size(), &wr, nullptr);
        CloseHandle(f);
    }
}

class SinkTarget : public IDropTarget {
public:
    // IDropTarget
    STDMETHOD(DragEnter)(IDataObject* obj, DWORD, POINTL, DWORD* effect) override {
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        hasHdrop_ = obj && obj->QueryGetData(&fe) == S_OK;
        *effect = hasHdrop_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    STDMETHOD(DragOver)(DWORD, POINTL, DWORD* effect) override {
        *effect = hasHdrop_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        return S_OK;
    }
    STDMETHOD(DragLeave)() override { return S_OK; }
    STDMETHOD(Drop)(IDataObject* obj, DWORD, POINTL, DWORD* effect) override {
        *effect = DROPEFFECT_NONE;
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (!obj || FAILED(obj->GetData(&fe, &stg))) {
            g_status = L"Drop 但没有 CF_HDROP";
            Log(L"DROP no-hdrop");
            InvalidateRect(g_hwnd, nullptr, TRUE);
            return S_OK;
        }
        *effect = DROPEFFECT_COPY;
        DROPFILES* df = (DROPFILES*)GlobalLock(stg.hGlobal);
        std::vector<std::wstring> paths;
        if (df->fWide) {
            const wchar_t* p = (const wchar_t*)((const uint8_t*)df + df->pFiles);
            while (*p) { paths.push_back(p); p += wcslen(p) + 1; }
        }
        GlobalUnlock(stg.hGlobal);
        ReleaseStgMedium(&stg);

        if (g_delayMs > 0) {
            UINT_PTR timer = g_nextTimer++;
            if (!SetTimer(g_hwnd, timer, (UINT)g_delayMs, nullptr)) {
                *effect = DROPEFFECT_NONE;
                Log(L"DROP timer failure");
                return S_OK;
            }
            g_pending.emplace(timer, Pending{std::move(paths)});
        } else VerifyDroppedFiles(paths);
        return S_OK;
    }
    // IUnknown
    STDMETHOD(QueryInterface)(REFIID riid, void** out) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) { *out = this; AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return ++refs_; }
    STDMETHOD_(ULONG, Release)() override { ULONG r = --refs_; if (!r) delete this; return r; }
private:
    ~SinkTarget() = default;
    LONG refs_ = 1;
    bool hasHdrop_ = false;
};

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TIMER) {
        auto it = g_pending.find(w);
        if (it != g_pending.end()) {
            KillTimer(hwnd, w);
            VerifyDroppedFiles(it->second.paths);
            g_pending.erase(it);
        }
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"ClipDock DropSink\nDrag an image here from history", -1, &rc,
                  DT_CENTER | DT_TOP);
        RECT rc2 = rc; rc2.top = 70;
        DrawTextW(dc, g_status.c_str(), -1, &rc2, DT_CENTER | DT_TOP | DT_WORDBREAK);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    if (wcsstr(cmd, L"--delay-ms")) {
        const wchar_t* p = wcsstr(cmd, L"--delay-ms") + 10;
        g_delayMs = _wtoi(p);
    }
    if (const wchar_t* p = wcsstr(cmd, L"--log")) {
        p += 5; while (*p == L' ') p++;
        g_logPath = p;
    }
    OleInitialize(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = L"ClipDockDropSink";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(WS_EX_TOPMOST, L"ClipDockDropSink", L"ClipDock DropSink",
                             WS_OVERLAPPEDWINDOW, 700, 100, 420, 300,
                             nullptr, nullptr, inst, nullptr);
    ShowWindow(g_hwnd, SW_SHOW);
    SinkTarget* t = new SinkTarget;
    RegisterDragDrop(g_hwnd, t);
    t->Release();
    Log(L"DROP-SINK start delay=%dms", g_delayMs);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) { TranslateMessage(&m); DispatchMessageW(&m); }
    RevokeDragDrop(g_hwnd);
    OleUninitialize();
    return 0;
}
