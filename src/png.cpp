#include "png.h"
#include <wincodec.h>
#include <shlwapi.h>
#include <new>

static IWICImagingFactory* WicFactory() {
    static IWICImagingFactory* f = [] {
        IWICImagingFactory* p = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_IWICImagingFactory, (void**)&p);
        return p;
    }();
    return f;
}

bool WicPngAvailable() {
    IWICImagingFactory* f = WicFactory();
    if (!f) return false;
    IWICBitmapEncoder* e = nullptr;
    HRESULT hr = f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e);
    if (e) e->Release();
    return SUCCEEDED(hr);
}

static bool ParseDibHeader(const uint8_t* p, size_t len, int& w, int& h, bool& topDown,
                           int& bpp, DWORD& compression, size_t& bitsOff, DWORD masks[3]) {
    if (len < 16) return false;
    DWORD hdrSize = *(const DWORD*)p;
    if (hdrSize != 124 && hdrSize != 108 && hdrSize != 40) return false;
    if (len < hdrSize) return false;
    const BITMAPINFOHEADER* bh = (const BITMAPINFOHEADER*)p;
    w = bh->biWidth;
    if (w <= 0 || bh->biHeight == 0) return false;
    topDown = bh->biHeight < 0;
    h = topDown ? -bh->biHeight : bh->biHeight;
    if ((int64_t)w * h > 100000000) return false; // sanity, 100 MP
    bpp = bh->biBitCount;
    compression = bh->biCompression;
    masks[0] = masks[1] = masks[2] = 0;
    bitsOff = hdrSize;
    if (compression == 3 /*BI_BITFIELDS*/) {
        if (hdrSize >= 52) {
            const DWORD* m = (const DWORD*)(p + 40);
            masks[0] = m[0]; masks[1] = m[1]; masks[2] = m[2];
        } else { // V3 header: masks follow the 40-byte header
            if (len < 40 + 12) return false;
            const DWORD* m = (const DWORD*)(p + 40);
            masks[0] = m[0]; masks[1] = m[1]; masks[2] = m[2];
            bitsOff = 40 + 12;
        }
    }
    if (compression == 3 && hdrSize >= 52) bitsOff = hdrSize;
    // color table for <=8bpp; we only support 24/32 so biClrUsed handling for those is n/a
    if (bpp != 24 && bpp != 32) return false;
    if (compression != 0 /*BI_RGB*/ && compression != 3) return false;
    return true;
}

static bool MasksAreStandard32(const DWORD m[3]) {
    return m[0] == 0x00FF0000 && m[1] == 0x0000FF00 && m[2] == 0x000000FF;
}

bool DibToRgba(HGLOBAL hDib, std::vector<uint8_t>& out, int& w, int& h) {
    if (!hDib) return false;
    SIZE_T len = GlobalSize(hDib);
    const uint8_t* p = (const uint8_t*)GlobalLock(hDib);
    if (!p) return false;
    bool ok = false;
    int bpp; DWORD comp; size_t bitsOff; DWORD masks[3]; bool topDown;
    if (ParseDibHeader(p, len, w, h, topDown, bpp, comp, bitsOff, masks)) {
        // BITFIELDS accepted only when standard BGR layout; anything else -> bail
        if (comp == 3 && !(bpp == 32 ? MasksAreStandard32(masks) : (masks[0]==0xFF0000 && masks[1]==0xFF00 && masks[2]==0xFF))) {
            GlobalUnlock(hDib); return false;
        }
        size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
        if (bitsOff + stride * (size_t)h <= len) {
            out.resize((size_t)w * h * 4);
            const uint8_t* bits = p + bitsOff;
            for (int y = 0; y < h; y++) {
                const uint8_t* src = bits + (topDown ? (size_t)y * stride : (size_t)(h - 1 - y) * stride);
                uint8_t* dst = out.data() + (size_t)y * w * 4;
                if (bpp == 32) {
                    for (int x = 0; x < w; x++) {
                        dst[x*4+0] = src[x*4+0];
                        dst[x*4+1] = src[x*4+1];
                        dst[x*4+2] = src[x*4+2];
                        dst[x*4+3] = 0xFF; // force opaque
                    }
                } else { // 24
                    for (int x = 0; x < w; x++) {
                        dst[x*4+0] = src[x*3+0];
                        dst[x*4+1] = src[x*3+1];
                        dst[x*4+2] = src[x*3+2];
                        dst[x*4+3] = 0xFF;
                    }
                }
            }
            ok = true;
        }
    }
    GlobalUnlock(hDib);
    return ok;
}

bool BitmapToRgba(HBITMAP hb, std::vector<uint8_t>& out, int& w, int& h) {
    if (!hb) return false;
    BITMAP bm{};
    if (!GetObjectW(hb, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return false;
    w = bm.bmWidth; h = bm.bmHeight;
    if ((int64_t)w * h > 100000000) return false;
    out.resize((size_t)w * h * 4);
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih); bih.biWidth = w; bih.biHeight = -h; // top-down
    bih.biPlanes = 1; bih.biBitCount = 32; bih.biCompression = BI_RGB;
    HDC hdc = GetDC(nullptr);
    int lines = GetDIBits(hdc, hb, 0, h, out.data(), (BITMAPINFO*)&bih, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines != h) { out.clear(); return false; }
    for (size_t i = 3; i < out.size(); i += 4) out[i] = 0xFF; // force opaque
    return true;
}

bool PngEncodeToFile(const wchar_t* path, const uint8_t* rgba, int w, int h) {
    IWICImagingFactory* f = WicFactory();
    if (!f || w <= 0 || h <= 0 || !rgba) return false;
    bool ok = false;
    IWICBitmap* bmp = nullptr;
    UINT stride = (UINT)w * 4;
    HRESULT hr = f->CreateBitmapFromMemory((UINT)w, (UINT)h, GUID_WICPixelFormat32bppBGRA,
                                           stride, stride * (UINT)h, (BYTE*)rgba, &bmp);
    if (SUCCEEDED(hr)) {
        IStream* st = nullptr;
        hr = SHCreateStreamOnFileEx(path, STGM_CREATE | STGM_WRITE | STGM_SHARE_DENY_WRITE,
                                    0, FALSE, nullptr, &st);
        if (SUCCEEDED(hr)) {
            IWICBitmapEncoder* enc = nullptr;
            if (SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache))) {
                IWICBitmapFrameEncode* frame = nullptr;
                if (SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr))) {
                    if (SUCCEEDED(frame->SetSize((UINT)w, (UINT)h))) {
                        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                        if (SUCCEEDED(frame->SetPixelFormat(&pf)) && pf == GUID_WICPixelFormat32bppBGRA) {
                            if (SUCCEEDED(frame->WriteSource(bmp, nullptr)) &&
                                SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()))
                                ok = true;
                        }
                    }
                    frame->Release();
                }
                enc->Release();
            }
            st->Release();
        }
        bmp->Release();
    }
    return ok;
}

bool PngDecodeFile(const wchar_t* path, std::vector<uint8_t>& out, int& w, int& h) {
    IWICImagingFactory* f = WicFactory();
    if (!f) return false;
    bool ok = false;
    IWICBitmapDecoder* dec = nullptr;
    if (SUCCEEDED(f->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
                                               WICDecodeMetadataCacheOnLoad, &dec))) {
        IWICBitmapFrameDecode* fr = nullptr;
        if (SUCCEEDED(dec->GetFrame(0, &fr))) {
            UINT uw, uh;
            if (SUCCEEDED(fr->GetSize(&uw, &uh))) {
                w = (int)uw; h = (int)uh;
                IWICFormatConverter* cv = nullptr;
                if (SUCCEEDED(f->CreateFormatConverter(&cv)) &&
                    SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA,
                                             WICBitmapDitherTypeNone, nullptr, 0.0,
                                             WICBitmapPaletteTypeCustom))) {
                    out.resize((size_t)w * h * 4);
                    ok = SUCCEEDED(cv->CopyPixels(nullptr, (UINT)w * 4, (UINT)out.size(), out.data()));
                    cv->Release();
                }
            }
            fr->Release();
        }
        dec->Release();
    }
    return ok;
}

bool WicDecodeFileToRgba(const wchar_t* path, std::vector<uint8_t>& out, int& w, int& h, size_t maxBytes) {
    IWICImagingFactory* f = WicFactory();
    if (!f) return false;
    IWICBitmapDecoder* dec = nullptr;
    HRESULT hr = f->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, &dec);
    if (FAILED(hr) || !dec) return false;
    bool ok = false;
    IWICBitmapFrameDecode* frame = nullptr;
    if (SUCCEEDED(dec->GetFrame(0, &frame)) && frame) {
        UINT uw = 0, uh = 0;
        if (SUCCEEDED(frame->GetSize(&uw, &uh)) && uw > 0 && uh > 0 &&
            (uint64_t)uw * uh * 4 <= maxBytes) {
            IWICFormatConverter* conv = nullptr;
            if (SUCCEEDED(f->CreateFormatConverter(&conv)) && conv &&
                SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                           WICBitmapDitherTypeNone, nullptr, 0.0,
                                           WICBitmapPaletteTypeCustom))) {
                std::vector<uint8_t> px((size_t)uw * uh * 4);
                if (SUCCEEDED(conv->CopyPixels(nullptr, uw * 4, (UINT)px.size(), px.data()))) {
                    for (size_t i = 3; i < px.size(); i += 4) px[i] = 0xFF; // opaque
                    out = std::move(px);
                    w = (int)uw; h = (int)uh;
                    ok = true;
                }
            }
            if (conv) conv->Release();
        }
        frame->Release();
    }
    dec->Release();
    return ok;
}
