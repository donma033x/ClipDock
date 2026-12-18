#include "capture.h"
#include "png.h"
#include "history.h"
#include <shlobj.h>
#include <set>

bool OpenClipboardRetry(HWND owner) {
    for (int i = 0; i < 5; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(25);
    }
    return false;
}

DWORD CurrentClipboardSeq() { return GetClipboardSequenceNumber(); }

bool ReadClipboardImage(Item& out) {
    if (!OpenClipboardRetry(nullptr)) return false;
    bool ok = false;
    HANDLE h = GetClipboardData(CF_DIBV5);
    if (h) ok = DibToRgba((HGLOBAL)h, out.rgba, out.w, out.h);
    if (!ok) {
        h = GetClipboardData(CF_DIB);
        if (h) ok = DibToRgba((HGLOBAL)h, out.rgba, out.w, out.h);
    }
    if (!ok) {
        h = GetClipboardData(CF_BITMAP);
        if (h) ok = BitmapToRgba((HBITMAP)h, out.rgba, out.w, out.h);
    }
    CloseClipboard();
    // 0.2.0: refuse oversized pixels before they enter history (and before
    // a retry-alloc loop); decode helpers already cap allocation internally.
    if (ok && (uint64_t)out.w * out.h * 4 > g_maxImgBytes) ok = false;
    if (ok) { out.isImage = true; GetLocalTime(&out.localTime); }
    return ok;
}

static bool ClipboardSingleFile(std::wstring& path) {
    if (!IsClipboardFormatAvailable(CF_HDROP)) return false;
    if (!OpenClipboardRetry(nullptr)) return false;
    bool ok = false;
    HANDLE h = GetClipboardData(CF_HDROP);
    if (h) {
        HDROP hd = (HDROP)h;
        if (DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0) == 1) {
            wchar_t buf[MAX_PATH * 4];
            if (DragQueryFileW(hd, 0, buf, MAX_PATH * 4) > 0) { path = buf; ok = true; }
        }
    }
    CloseClipboard();
    return ok;
}

static std::wstring ExtOf(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    size_t sep = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return L"";
    std::wstring e = path.substr(dot + 1);
    for (auto& c : e) c = (wchar_t)towlower(c);
    return e;
}

static bool IsImageExt(const std::wstring& e) {
    static const std::set<std::wstring> kImg{
        L"png", L"jpg", L"jpeg", L"bmp", L"gif", L"tif", L"tiff", L"webp"};
    return kImg.count(e) != 0;
}

bool ReadClipboardImageFile(Item& out) {
    std::wstring path;
    if (!ClipboardSingleFile(path)) return false;
    if (!IsImageExt(ExtOf(path))) return false;
    std::vector<uint8_t> px; int w = 0, h = 0;
    if (!WicDecodeFileToRgba(path.c_str(), px, w, h, g_maxImgBytes)) return false;
    out.rgba = std::move(px); out.w = w; out.h = h;
    out.isImage = true; GetLocalTime(&out.localTime);
    return true;
}

bool ReadClipboardFile(Item& out, const std::vector<std::wstring>& exts) {
    std::wstring path;
    if (!ClipboardSingleFile(path)) return false;
    std::wstring ext = ExtOf(path);
    bool allowed = false;
    for (auto& e : exts) if (e == ext) { allowed = true; break; }
    if (!allowed) return false;
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return false;
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    out.isFile = true;
    out.filePath = path;
    out.fileSize = ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    GetLocalTime(&out.localTime);
    return true;
}

bool ReadClipboardText(Item& out) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboardRetry(nullptr)) return false;
    bool ok = false;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* p = (const wchar_t*)GlobalLock(h);
        if (p && *p) { out.text = p; ok = true; }
        if (p) GlobalUnlock(h);
    }
    CloseClipboard();
    if (ok) { out.isImage = false; GetLocalTime(&out.localTime); }
    return ok;
}

bool WriteClipboardItem(const Item& it) {
    if (!OpenClipboardRetry(nullptr)) return false;
    bool ok = false;
    if (EmptyClipboard()) {
        if (it.isFile) {
            size_t pathChars = it.filePath.size() + 1;
            size_t bytes = sizeof(DROPFILES) + (pathChars + 1) * sizeof(wchar_t);
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
            if (g) {
                DROPFILES* df = (DROPFILES*)GlobalLock(g);
                df->pFiles = sizeof(DROPFILES);
                df->fWide = TRUE;
                memcpy((uint8_t*)df + sizeof(DROPFILES), it.filePath.c_str(),
                       pathChars * sizeof(wchar_t));
                GlobalUnlock(g);
                ok = SetClipboardData(CF_HDROP, g) != nullptr;
                if (!ok) GlobalFree(g);
            }
        } else if (!it.isImage) {
            size_t bytes = (it.text.size() + 1) * sizeof(wchar_t);
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (g) {
                memcpy(GlobalLock(g), it.text.c_str(), bytes);
                GlobalUnlock(g);
                ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;
                if (!ok) GlobalFree(g);
            }
        } else {
            // CF_DIBV5, 32bpp BI_RGB bottom-up, alpha forced opaque
            size_t stride = (size_t)it.w * 4;
            size_t imgBytes = stride * it.h;
            size_t total = sizeof(BITMAPV5HEADER) + imgBytes;
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, total);
            if (g) {
                uint8_t* p = (uint8_t*)GlobalLock(g);
                BITMAPV5HEADER& h5 = *(BITMAPV5HEADER*)p;
                ZeroMemory(&h5, sizeof(h5));
                h5.bV5Size = sizeof(BITMAPV5HEADER);
                h5.bV5Width = it.w; h5.bV5Height = it.h; // bottom-up
                h5.bV5Planes = 1; h5.bV5BitCount = 32;
                h5.bV5Compression = BI_BITFIELDS;
                h5.bV5RedMask = 0x00FF0000; h5.bV5GreenMask = 0x0000FF00;
                h5.bV5BlueMask = 0x000000FF; h5.bV5AlphaMask = 0xFF000000;
                h5.bV5CSType = LCS_sRGB;
                uint8_t* bits = p + sizeof(BITMAPV5HEADER);
                for (int y = 0; y < it.h; y++)
                    memcpy(bits + (size_t)(it.h - 1 - y) * stride,
                           it.rgba.data() + (size_t)y * stride, stride);
                GlobalUnlock(g);
                ok = SetClipboardData(CF_DIBV5, g) != nullptr;
                if (!ok) GlobalFree(g);
            }
        }
    }
    CloseClipboard();
    return ok;
}
