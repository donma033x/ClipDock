#include "dragdata.h"
#include "tempfiles.h"
#include <shlobj.h>
#include <shlwapi.h>

static CLIPFORMAT g_prefDropEffect = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);

STDMETHODIMP DragDataObject::QueryInterface(REFIID riid, void** out) {
    if (riid == IID_IUnknown || riid == IID_IDataObject) { *out = this; AddRef(); return S_OK; }
    *out = nullptr; return E_NOINTERFACE;
}

STDMETHODIMP DragDropSource::QueryInterface(REFIID riid, void** out) {
    if (riid == IID_IUnknown || riid == IID_IDropSource) { *out = this; AddRef(); return S_OK; }
    *out = nullptr; return E_NOINTERFACE;
}

static bool Wants(FORMATETC* fe, CLIPFORMAT cf, DWORD tymed) {
    return fe && fe->cfFormat == cf && (fe->tymed & tymed) &&
           fe->dwAspect == DVASPECT_CONTENT && fe->lindex == -1;
}

STDMETHODIMP DragDataObject::QueryGetData(FORMATETC* fe) {
    if ((item_.isImage || item_.isFile) && Wants(fe, CF_HDROP, TYMED_HGLOBAL)) return S_OK;
    if (!item_.isImage && !item_.isFile && Wants(fe, CF_UNICODETEXT, TYMED_HGLOBAL)) return S_OK;
    if (Wants(fe, g_prefDropEffect, TYMED_HGLOBAL)) return S_OK;
    return DV_E_FORMATETC;
}

STDMETHODIMP DragDataObject::GetData(FORMATETC* fe, STGMEDIUM* stg) {
    ZeroMemory(stg, sizeof(*stg));
    if ((item_.isImage || item_.isFile) && Wants(fe, CF_HDROP, TYMED_HGLOBAL)) return RenderHdrop(stg);
    if (!item_.isImage && !item_.isFile && Wants(fe, CF_UNICODETEXT, TYMED_HGLOBAL)) return RenderUnicode(stg);
    if (Wants(fe, g_prefDropEffect, TYMED_HGLOBAL)) return RenderDropEffect(stg);
    return DV_E_FORMATETC;
}

HRESULT DragDataObject::RenderHdrop(STGMEDIUM* stg) {
    if (tempPath_.empty()) {
        if (item_.isFile) {
            tempPath_ = item_.filePath;   // reference: hand the ORIGINAL path to the target
        } else {
            tempPath_ = tempfiles::Materialize(item_);   // real PNG bytes via WIC, now on disk
            if (tempPath_.empty()) return E_FAIL;
        }
    }
    size_t pathChars = tempPath_.size() + 1;         // incl. first NUL
    size_t bytes = sizeof(DROPFILES) + (pathChars + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!g) return E_OUTOFMEMORY;
    DROPFILES* df = (DROPFILES*)GlobalLock(g);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy((uint8_t*)df + sizeof(DROPFILES), tempPath_.c_str(), pathChars * sizeof(wchar_t));
    GlobalUnlock(g);
    stg->tymed = TYMED_HGLOBAL;
    stg->hGlobal = g;
    stg->pUnkForRelease = nullptr;
    return S_OK;
}

HRESULT DragDataObject::RenderUnicode(STGMEDIUM* stg) {
    size_t bytes = (item_.text.size() + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!g) return E_OUTOFMEMORY;
    memcpy(GlobalLock(g), item_.text.c_str(), bytes);
    GlobalUnlock(g);
    stg->tymed = TYMED_HGLOBAL;
    stg->hGlobal = g;
    stg->pUnkForRelease = nullptr;
    return S_OK;
}

HRESULT DragDataObject::RenderDropEffect(STGMEDIUM* stg) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!g) return E_OUTOFMEMORY;
    *(DWORD*)GlobalLock(g) = DROPEFFECT_COPY;
    GlobalUnlock(g);
    stg->tymed = TYMED_HGLOBAL;
    stg->hGlobal = g;
    stg->pUnkForRelease = nullptr;
    return S_OK;
}

STDMETHODIMP DragDataObject::EnumFormatEtc(DWORD dir, IEnumFORMATETC** out) {
    if (dir != DATADIR_GET) return E_NOTIMPL;
    FORMATETC list[2];
    UINT n = 0;
    list[n++] = FORMATETC{g_prefDropEffect, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    list[n++] = (item_.isImage || item_.isFile)
        ? FORMATETC{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}
        : FORMATETC{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return SHCreateStdEnumFmtEtc(n, list, out);
}

DWORD RunItemDrag(HWND, const Item& it) {
    DragDataObject* data = new DragDataObject(it);
    DragDropSource* src = new DragDropSource;
    DWORD effect = DROPEFFECT_NONE;
    // Render once up-front for images so the file exists before the drag loop
    // (some targets probe CF_HDROP on DragEnter, before any drop).
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if ((it.isImage || it.isFile) && data->QueryGetData(&fe) == S_OK) {
        if (FAILED(data->GetData(&fe, &stg))) {
            if (it.isImage && !data->TempPath().empty())
                tempfiles::EndDrag(data->TempPath(), DROPEFFECT_NONE);
            data->Release();
            src->Release();
            return DROPEFFECT_SCROLL; // internal write/materialization failure sentinel
        }
        ReleaseStgMedium(&stg);
        if (it.isImage) tempfiles::BeginDrag(data->TempPath());
    }
    HRESULT hr = DoDragDrop(data, src, DROPEFFECT_COPY, &effect);
    if (FAILED(hr)) effect = DROPEFFECT_NONE;
    if (it.isImage && !data->TempPath().empty())
        tempfiles::EndDrag(data->TempPath(), effect);
    ULONG r = data->Release();
    (void)r;
    src->Release();
    return effect;
}
