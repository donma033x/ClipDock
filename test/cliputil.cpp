// ClipDock ClipUtil - console clipboard fixture tool for e2e tests.
//   cliputil setimg <png>     put PNG on clipboard as CF_DIBV5 (via WIC decode)
//   cliputil settext <utf8>   put text on clipboard as CF_UNICODETEXT
//   cliputil gettext          print clipboard text as UTF-8 on stdout
//   cliputil hasimg           exit 0 when an image format is on the clipboard
//   cliputil clear            empty the clipboard
#include "../src/common.h"
#include "../src/png.h"
#include "../src/capture.h"
#include <shlobj.h>
#include <cstdio>

static std::wstring U8(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring r(n - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, r.data(), n);
    return r;
}
static std::string N8(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string r(n - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, r.data(), n, nullptr, nullptr);
    return r;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: setimg|settext|gettext|hasimg|clear\n"); return 2; }
    OleInitialize(nullptr);
    int rc = 2;
    if (!strcmp(argv[1], "setimg") && argc >= 3) {
        std::vector<uint8_t> px; int w, h;
        if (PngDecodeFile(U8(argv[2]).c_str(), px, w, h)) {
            Item it; it.isImage = true; it.w = w; it.h = h; it.rgba = std::move(px);
            rc = WriteClipboardItem(it) ? 0 : 1;
            printf("setimg %s (%dx%d)\n", rc ? "FAIL" : "ok", w, h);
        } else { printf("setimg decode FAIL\n"); rc = 1; }
    } else if (!strcmp(argv[1], "settext") && argc >= 3) {
        Item it; it.text = U8(argv[2]);
        rc = WriteClipboardItem(it) ? 0 : 1;
        printf("settext %s\n", rc ? "FAIL" : "ok");
    } else if (!strcmp(argv[1], "gettext")) {
        Item it;
        if (ReadClipboardText(it)) { printf("%s", N8(it.text).c_str()); rc = 0; }
        else rc = 1;
    } else if (!strcmp(argv[1], "hasimg")) {
        bool has = IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB) ||
                   IsClipboardFormatAvailable(CF_BITMAP);
        rc = has ? 0 : 1;
        printf("hasimg %s\n", has ? "yes" : "no");
    } else if (!strcmp(argv[1], "settextfile") && argc >= 3) {
        std::wstring path = U8(argv[2]);
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) { printf("open FAIL\n"); rc = 1; }
        else {
            DWORD sz = GetFileSize(f, nullptr);
            std::string buf(sz, 0);
            DWORD rd; ReadFile(f, buf.data(), sz, &rd, nullptr);
            CloseHandle(f);
            Item it; it.text = U8(buf.c_str());
            rc = WriteClipboardItem(it) ? 0 : 1;
            printf("settextfile %s (%zu bytes)\n", rc ? "FAIL" : "ok", buf.size());
        }
    } else if (!strcmp(argv[1], "hashimg") && argc >= 3) {
        std::vector<uint8_t> px; int w, h;
        if (PngDecodeFile(U8(argv[2]).c_str(), px, w, h)) {
            printf("%016llX %dx%d\n", (unsigned long long)FnvaHash(px.data(), px.size()), w, h);
            rc = 0;
        } else rc = 1;
    } else if (!strcmp(argv[1], "setfile") && argc >= 3) {
        // emulate Explorer "copy" of one file: CF_HDROP with the wide path
        std::wstring path = U8(argv[2]);
        if (!OpenClipboard(nullptr)) { printf("open FAIL\n"); rc = 1; }
        else {
            EmptyClipboard();
            size_t pathChars = path.size() + 1;
            size_t bytes = sizeof(DROPFILES) + (pathChars + 1) * sizeof(wchar_t);
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
            DROPFILES* df = (DROPFILES*)GlobalLock(g);
            df->pFiles = sizeof(DROPFILES);
            df->fWide = TRUE;
            memcpy((uint8_t*)df + sizeof(DROPFILES), path.c_str(), pathChars * sizeof(wchar_t));
            GlobalUnlock(g);
            rc = SetClipboardData(CF_HDROP, g) ? 0 : 1;
            if (rc) GlobalFree(g);
            CloseClipboard();
            printf("setfile %s\n", rc ? "FAIL" : "ok");
        }
    } else if (!strcmp(argv[1], "hasfile") && argc >= 3) {
        // exit 0 when the clipboard CF_HDROP's single path equals argv[2]
        std::wstring want = U8(argv[2]);
        bool match = false;
        if (OpenClipboard(nullptr)) {
            HANDLE h = GetClipboardData(CF_HDROP);
            if (h && DragQueryFileW((HDROP)h, 0xFFFFFFFF, nullptr, 0) == 1) {
                wchar_t buf[MAX_PATH * 4];
                if (DragQueryFileW((HDROP)h, 0, buf, MAX_PATH * 4) > 0) match = want == buf;
            }
            CloseClipboard();
        }
        printf("hasfile %s\n", match ? "yes" : "no");
        rc = match ? 0 : 1;
    } else if (!strcmp(argv[1], "showlist")) {
        HWND mon = FindWindowW(L"ClipDockMon", nullptr);
        if (mon) { PostMessageW(mon, WM_APP + 2, 0, 0); rc = 0; printf("showlist posted\n"); }
        else { printf("showlist: app not found\n"); rc = 1; }
    } else if (!strcmp(argv[1], "hold") && argc >= 3) {
        if (OpenClipboard(nullptr)) { Sleep(atoi(argv[2])); CloseClipboard(); rc = 0; }
        else rc = 1;
    } else if (!strcmp(argv[1], "clear")) {
        rc = (OpenClipboardRetry(nullptr) && EmptyClipboard() && (CloseClipboard(), true)) ? 0 : 1;
        printf("clear %s\n", rc ? "FAIL" : "ok");
    }
    OleUninitialize();
    return rc;
}
