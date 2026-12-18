// ClipDock - OLE drag source: real temp PNG as CF_HDROP, copy-only. Original code.
#pragma once
#include "common.h"
#include <objidl.h>

// Data object for dragging one history item. Image items expose CF_HDROP
// (real temp PNG, rendered on GetData) + Preferred DropEffect=copy;
// text items additionally expose CF_UNICODETEXT.
class DragDataObject : public IDataObject {
public:
    explicit DragDataObject(const Item& it) : item_(it) {}
    // IDataObject
    STDMETHOD(GetData)(FORMATETC* fe, STGMEDIUM* stg) override;
    STDMETHOD(GetDataHere)(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    STDMETHOD(QueryGetData)(FORMATETC* fe) override;
    STDMETHOD(GetCanonicalFormatEtc)(FORMATETC*, FORMATETC* feo) override { feo->ptd = nullptr; return E_NOTIMPL; }
    STDMETHOD(SetData)(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    STDMETHOD(EnumFormatEtc)(DWORD dir, IEnumFORMATETC** out) override;
    STDMETHOD(DAdvise)(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHOD(DUnadvise)(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHOD(EnumDAdvise)(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
    // IUnknown
    STDMETHOD(QueryInterface)(REFIID riid, void** out) override;
    STDMETHOD_(ULONG, AddRef)() override { return ++refs_; }
    STDMETHOD_(ULONG, Release)() override { ULONG r = --refs_; if (!r) delete this; return r; }
    const std::wstring& TempPath() const { return tempPath_; }
private:
    ~DragDataObject() = default;
    HRESULT RenderHdrop(STGMEDIUM* stg);
    HRESULT RenderUnicode(STGMEDIUM* stg);
    HRESULT RenderDropEffect(STGMEDIUM* stg);
    Item item_;
    std::wstring tempPath_;
    LONG refs_ = 1;
};

class DragDropSource : public IDropSource {
public:
    STDMETHOD(QueryContinueDrag)(BOOL esc, DWORD keys) override {
        if (esc) return DRAGDROP_S_CANCEL;
        if (!(keys & (MK_LBUTTON | MK_RBUTTON))) return DRAGDROP_S_DROP;
        return S_OK;
    }
    STDMETHOD(GiveFeedback)(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
    STDMETHOD(QueryInterface)(REFIID riid, void** out) override;
    STDMETHOD_(ULONG, AddRef)() override { return ++refs_; }
    STDMETHOD_(ULONG, Release)() override { ULONG r = --refs_; if (!r) delete this; return r; }
private:
    ~DragDropSource() = default;
    LONG refs_ = 1;
};

// Run the modal drag loop for an item. Returns the performed effect
// (DROPEFFECT_NONE when cancelled/refused). Handles temp lifecycle marks.
DWORD RunItemDrag(HWND owner, const Item& it);
