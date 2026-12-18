// ClipDock - tray app, list window, capture loop, drag-out. Original code.
// C++ / Win32 only, static CRT, single portable EXE. No network, no telemetry,
// no content logging. History lives in memory only and dies with the process.
#include "common.h"
#include "history.h"
#include "png.h"
#include "tempfiles.h"
#include "config.h"
#include "capture.h"
#include "dragdata.h"
#include "persist.h"
#include "resource.h"
#include <windowsx.h>
#include <shlobj.h>
#include <algorithm>
#include <commdlg.h>
#include <wtsapi32.h>

#ifndef NIN_BALLOONCLICK
#define NIN_BALLOONCLICK (WM_USER + 5)
#endif
#include <cstdio>


static HINSTANCE g_inst;
static HWND g_mon;                  // hidden monitor window
static HWND g_listWnd, g_listBox, g_emptyLabel, g_pinBtn, g_autoHideChk, g_hideBtn, g_recChk, g_setBtn;
static std::wstring g_iniPath;
static bool g_diskWarned = false;
static bool g_pinned = true;
static bool g_autoHide = false;   // Keep the list open unless the user enables auto-hide.
static Config g_cfg;
static bool g_recording = false;    // plan: capture OFF by default
static bool g_autoLocked = false;   // lock screen auto-pause
static NOTIFYICONDATAW g_nid{};
static HICON g_iconOn, g_iconOff;
static HFONT g_font, g_fontSmall;
static DWORD g_lastSeq = 0;
static bool g_settingClip = false;
static UINT g_taskbarCreated;
static bool g_hotkeyWarned = false;

#define WM_TRAYICON   (WM_APP + 1)
#define WM_SHOWLIST   (WM_APP + 2)
#define IDM_SHOWLIST  40001
#define IDM_TOGGLE    40002
#define IDM_CLEANTMP  40003
#define IDM_ABOUT     40004
#define IDM_EXIT      40005
#define IDM_REUSE     40101
#define IDM_SAVEAS    40102
#define IDM_DELITEM   40103
#define IDM_CLEARALL  40104
#define IDC_PINBTN    1002
#define IDC_AUTOHIDE  1003
#define IDC_RECCHECK  1005
#define IDC_SETBTN    1006
#define IDC_HIDEBTN   1004
#define LIST_HEADER_H 30
#define TIMER_SWEEP   7
#define TIMER_PAGE    8

static void RefreshList();
static void TrayTip(const wchar_t* title, const wchar_t* text);
static bool g_quiet = false;

static bool EffectiveRecording() { return g_recording && !g_autoLocked; }

static void UpdateTray() {
    g_nid.hIcon = EffectiveRecording() ? g_iconOn : g_iconOff;
    const wchar_t* state = EffectiveRecording() ? L"记录中" : (g_recording ? L"锁屏暂停" : L"已暂停");
    swprintf_s(g_nid.szTip, 128, L"%s 剪贴坞 - %s", CLIPDOCK_NAME, state);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void TrayTipEx(const wchar_t* title, const wchar_t* text, bool important) {
    if (g_quiet && !important) return;
    g_nid.uFlags = NIF_INFO;
    swprintf_s(g_nid.szInfoTitle, 64, L"%s", title);
    swprintf_s(g_nid.szInfo, 256, L"%s", text);
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
}
static void TrayTip(const wchar_t* title, const wchar_t* text) { TrayTipEx(title, text, false); }

static void OnClipboardUpdate() {
    DWORD seq = CurrentClipboardSeq();
    if (g_settingClip) {          // swallow exactly our own write-back
        g_settingClip = false;
        g_lastSeq = seq;
        return;
    }
    if (seq == g_lastSeq) return;
    g_lastSeq = seq;
    if (!EffectiveRecording()) return;

    Item it;
    AddResult r = AddResult::Empty;
    if (ReadClipboardImage(it))                 r = g_history.Add(std::move(it));
    else if (ReadClipboardImageFile(it))        r = g_history.Add(std::move(it));
    else if (ReadClipboardFile(it, g_cfg.fileTypes)) r = g_history.Add(std::move(it));
    else if (ReadClipboardText(it))             r = g_history.Add(std::move(it));
    if (r == AddResult::TooBig) TrayTipEx(CLIPDOCK_NAME, L"内容超过大小限制，已跳过", true);
    if (r == AddResult::Added) {
        RefreshList();
        if (g_persistOn) {
            if (Persist_Stat().writePaused && !g_diskWarned) {
                g_diskWarned = true;
                TrayTipEx(CLIPDOCK_NAME,
                    L"磁盘空间不足：新记录只存在内存，退出后不会保留；已保存的历史不受影响", true);
            } else if (!Persist_Stat().writePaused) g_diskWarned = false;
        }
    }
}

// 0.3.0: current-user login auto-start (HKCU Run, reversible, no elevation)
static bool GetAutoStart() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    DWORD sz = 0, type = 0;
    LSTATUS r = RegQueryValueExW(k, L"ClipDock", nullptr, &type, nullptr, &sz);
    RegCloseKey(k);
    return r == ERROR_SUCCESS || r == ERROR_MORE_DATA;
}
static bool SetAutoStart(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                        0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LSTATUS r;
    if (on) {
        wchar_t exe[MAX_PATH]{}; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
        r = RegSetValueExW(k, L"ClipDock", 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * 2));
    } else {
        r = RegDeleteValueW(k, L"ClipDock");
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

// 0.3.0: load the full payload of a persisted (partial) item into scratch.
static Item g_loadedCopy;
static const Item* EnsureContent(const Item* it) {
    if (!it || !it->partial) return it;
    g_loadedCopy = *it;
    if (!Persist_LoadContent(g_loadedCopy)) return nullptr;
    return &g_loadedCopy;
}

static std::wstring PreviewOf(const Item& it) {
    if (it.isFile) {
        size_t sep = it.filePath.find_last_of(L"\\/");
        std::wstring name = sep == std::wstring::npos ? it.filePath : it.filePath.substr(sep + 1);
        std::wstring p = L"文件：" + name + L" · " + FormatSize(it.fileSize);
        if (GetFileAttributesW(it.filePath.c_str()) == INVALID_FILE_ATTRIBUTES)
            p += L"（原文件已丢失）";
        return p;
    }
    if (it.isImage) {
        wchar_t b[64];
        swprintf_s(b, 64, L"图片 %d x %d", it.w, it.h);
        return b;
    }
    std::wstring p;
    p.reserve(80);
    for (wchar_t c : it.text) {
        if (p.size() >= 80) { p += L"…"; break; }
        p += (c == L'\r' || c == L'\n' || c == L'\t') ? L' ' : c;
    }
    return p;
}

static void RefreshList() {
    if (!g_listBox) return;
    SendMessageW(g_listBox, LB_RESETCONTENT, 0, 0);
    for (auto& it : g_history.Items()) {
        LRESULT i = SendMessageW(g_listBox, LB_ADDSTRING, 0, (LPARAM)L"");
        SendMessageW(g_listBox, LB_SETITEMDATA, i, (LPARAM)it.id);
    }
    bool empty = g_history.Items().empty();
    ShowWindow(g_emptyLabel, empty ? SW_SHOW : SW_HIDE);
}

static void HideListWindow() {
    ShowWindow(g_listWnd, SW_HIDE);
}


static void ReuseItem(uint64_t id) {
    const Item* it = EnsureContent(g_history.Get(id));
    if (!it) { TrayTipEx(CLIPDOCK_NAME, L"该记录的内容已不在硬盘上，无法放回剪贴板", true); return; }
    if (it->isFile && GetFileAttributesW(it->filePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        TrayTipEx(CLIPDOCK_NAME, L"原文件已不在原位置，无法放回剪贴板", true);
        return;
    }
    if (WriteClipboardItem(*it)) {
        g_settingClip = true;              // swallow our own update
        if (g_autoHide) HideListWindow();  // default: keep the list open
        TrayTip(CLIPDOCK_NAME, L"已放回剪贴板，可按 Ctrl+V 粘贴");
    } else {
        TrayTipEx(CLIPDOCK_NAME, L"剪贴板正被占用，请稍后再试", true);
    }
}

static void SaveItemAs(uint64_t id) {
    const Item* it = EnsureContent(g_history.Get(id));
    if (!it) { TrayTipEx(CLIPDOCK_NAME, L"该记录的内容已不在硬盘上，无法另存", true); return; }
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_listWnd;
    ofn.lpstrFile = file; ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (it->isImage) {
        ofn.lpstrFilter = L"PNG 图片 (*.png)\0*.png\0\0";
        ofn.lpstrDefExt = L"png";
        wcscpy_s(file, MAX_PATH, L"clipboard.png");
    } else {
        ofn.lpstrFilter = L"文本文件 (*.txt)\0*.txt\0\0";
        ofn.lpstrDefExt = L"txt";
        wcscpy_s(file, MAX_PATH, L"clipboard.txt");
    }
    if (!GetSaveFileNameW(&ofn)) return;
    bool ok = false;
    if (it->isImage) {
        ok = PngEncodeToFile(file, it->rgba.data(), it->w, it->h);
    } else {
        HANDLE f = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wr;
            const wchar_t bom = 0xFEFF;
            WriteFile(f, &bom, 2, &wr, nullptr);
            WriteFile(f, it->text.data(), (DWORD)(it->text.size() * 2), &wr, nullptr);
            CloseHandle(f);
            ok = true;
        }
    }
    TrayTip(CLIPDOCK_NAME, ok ? L"已另存" : L"另存失败（目标不可写？）");
}

static uint64_t SelectedItemId() {
    LRESULT sel = SendMessageW(g_listBox, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR) return 0;
    return (uint64_t)SendMessageW(g_listBox, LB_GETITEMDATA, sel, 0);
}

// ---- listbox subclass: drag initiation + keys ----
static WNDPROC g_oldLbProc;
static uint64_t g_pointerItem = 0;
static POINT g_pointerStart{};

static uint64_t ItemAtPoint(HWND hwnd, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    const DWORD r = (DWORD)SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lp);
    RECT item{};
    if (HIWORD(r) || SendMessageW(hwnd, LB_GETITEMRECT, LOWORD(r), (LPARAM)&item) == LB_ERR ||
        !PtInRect(&item, pt)) return 0;
    return (uint64_t)SendMessageW(hwnd, LB_GETITEMDATA, LOWORD(r), 0);
}

static LRESULT CALLBACK LbProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_RBUTTONDOWN: {
        if (ItemAtPoint(hwnd, lParam))
            SendMessageW(hwnd, LB_SETCURSEL, LOWORD(SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam)), 0);
        else
            SendMessageW(hwnd, LB_SETCURSEL, (WPARAM)-1, 0);
        break;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        g_pointerItem = ItemAtPoint(hwnd, lParam);
        if (!g_pointerItem) break;
        g_pointerStart = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        SendMessageW(hwnd, LB_SETCURSEL, LOWORD(SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam)), 0);
        SetFocus(hwnd);
        SetCapture(hwnd);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_pointerItem && (wParam & MK_LBUTTON) &&
            (abs(GET_X_LPARAM(lParam) - g_pointerStart.x) >= std::max(1, GetSystemMetrics(SM_CXDRAG)) ||
             abs(GET_Y_LPARAM(lParam) - g_pointerStart.y) >= std::max(1, GetSystemMetrics(SM_CYDRAG)))) {
            uint64_t id = g_pointerItem;
            g_pointerItem = 0;
            ReleaseCapture();
            const Item* it = EnsureContent(g_history.Get(id));
            if (!it) TrayTipEx(CLIPDOCK_NAME, L"该记录的内容已不在硬盘上，无法拖出", true);
            if (it) {
                if (it->isFile && GetFileAttributesW(it->filePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    TrayTipEx(CLIPDOCK_NAME, L"原文件已不在原位置，无法拖出", true);
                } else if (it->isImage && tempfiles::Dir().empty()) {
                    TrayTipEx(CLIPDOCK_NAME, L"临时目录不可用，无法拖出；复制功能不受影响", true);
                } else {
                    DWORD effect = RunItemDrag(g_listWnd, *it);
                    if (effect == DROPEFFECT_SCROLL)
                        TrayTipEx(CLIPDOCK_NAME, it->isFile
                            ? L"无法拖出该文件（目标不可用？）；仍可复制"
                            : L"无法写入临时 PNG（目录不可写或已达上限）；仍可复制", true);
                    RefreshList();
                }
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_pointerItem) {
            uint64_t id = g_pointerItem;
            g_pointerItem = 0;
            ReleaseCapture();
            if (ItemAtPoint(hwnd, lParam) == id) ReuseItem(id);
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        g_pointerItem = 0;
        break;
    case WM_KEYDOWN:
        if (wParam == VK_RETURN) { uint64_t id = SelectedItemId(); if (id) ReuseItem(id); return 0; }
        if (wParam == VK_ESCAPE) { HideListWindow(); return 0; }
        if (wParam == VK_DELETE) {
            uint64_t id = SelectedItemId();
            if (id) { g_history.Remove(id); RefreshList(); }
            return 0;
        }
        break;
    }
    return CallWindowProcW(g_oldLbProc, hwnd, msg, wParam, lParam);
}

// ---- settings dialog (0.3.0) ----
static const wchar_t* kCatDoc = L"txt md pdf doc docx xls xlsx ppt pptx csv rtf";
static const wchar_t* kCatZip = L"zip 7z rar tar gz";
static const wchar_t* kCatAV  = L"mp3 wav flac mp4 mkv avi mov webm";
static const wchar_t* kCatImg = L"png jpg jpeg bmp gif tif tiff webp"; // always on, not shown

static std::vector<std::wstring> SplitExts(const std::wstring& list) {
    std::vector<std::wstring> v; std::wstring cur;
    for (wchar_t ch : list + L' ') {
        if (ch == L',' || ch == L';' || ch == L' ' || ch == L'\t') {
            if (!cur.empty()) {
                for (auto& c : cur) c = (wchar_t)towlower(c);
                if (cur.front() == L'.') cur.erase(cur.begin());
                if (!cur.empty()) v.push_back(cur);
                cur.clear();
            }
        } else cur += ch;
    }
    return v;
}
static bool HasAll(const std::vector<std::wstring>& have, const wchar_t* members) {
    for (auto& m : SplitExts(members)) {
        bool found = false;
        for (auto& e : have) if (e == m) { found = true; break; }
        if (!found) return false;
    }
    return true;
}
static void MergeInto(std::vector<std::wstring>& v, const wchar_t* members) {
    for (auto& m : SplitExts(members)) {
        bool found = false;
        for (auto& e : v) if (e == m) { found = true; break; }
        if (!found) v.push_back(m);
    }
}

// 0.3.0: settings pages (tabbed). Controls keep their IDs; GetDlgItem from the
// frame finds them inside child pages. Page procs forward commands to the frame.
// 0.3.0: tabbed settings. One dialog template holds all controls; the tab strip
// is created in code and page visibility toggles by control ID lists.
static const int kPageIds[3][16] = {
    {IDC_G_L1, IDC_SET_IMAGEMB, IDC_G_L2, IDC_SET_HOTKEY, IDC_SET_RECSTART, IDC_SET_QUIET,
     IDC_SET_AUTOHIDE, IDC_SET_AUTORUN, IDC_G_L3, 0},
    {IDC_SET_PERSIST, IDC_SET_WIPE, IDC_H_L1, IDC_SET_MAXENT, IDC_SET_UNLIMITED,
     IDC_H_L2, IDC_SET_HISTDIR, IDC_SET_HDIRBROWSE, IDC_H_L3, IDC_H_L4, IDC_H_L5, 0},
    {IDC_F_G1, IDC_SET_CAT_DOC, IDC_SET_CAT_ZIP, IDC_SET_CAT_AV, IDC_F_L1, IDC_F_L2,
     IDC_SET_CUSTOM, IDC_F_L3, 0},
};
static HWND g_setTab = nullptr;
static void SettingsSelectTab(HWND dlg, int i) {
    static bool s_inSelect = false;   // SetCurSel fires TCN_SELCHANGE too
    if (s_inSelect) return;
    s_inSelect = true;
    if (g_setTab && TabCtrl_GetCurSel(g_setTab) != i) TabCtrl_SetCurSel(g_setTab, i);
    for (int pg = 0; pg < 3; pg++)
        for (const int* id = kPageIds[pg]; *id; id++)
            ShowWindow(GetDlgItem(dlg, *id), pg == i ? SW_SHOW : SW_HIDE);
    s_inSelect = false;
}

static INT_PTR CALLBACK SettingsProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG: {
        static const wchar_t* kTitles[3] = {L"常规", L"历史", L"文件类型"};
        RECT trc{6, 6, 244, 30};   // dialog units: tab strip area at the top
        MapDialogRect(dlg, &trc);
        g_setTab = CreateWindowExW(0, WC_TABCONTROLW, L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
            trc.left, trc.top, trc.right - trc.left, 24, dlg, (HMENU)(INT_PTR)IDC_SET_TAB, g_inst, nullptr);
        SendMessageW(g_setTab, WM_SETFONT, (WPARAM)g_font, TRUE);
        for (int i = 0; i < 3; i++) {
            TCITEMW ti{}; ti.mask = TCIF_TEXT; ti.pszText = (LPWSTR)kTitles[i];
            TabCtrl_InsertItem(g_setTab, i, &ti);
        }
        SettingsSelectTab(dlg, 0);
        wchar_t b[16]; swprintf_s(b, 16, L"%u", (unsigned)(g_maxImgBytes / 1024 / 1024));
        SetDlgItemTextW(dlg, IDC_SET_IMAGEMB, b);
        CheckDlgButton(dlg, IDC_SET_CAT_DOC, HasAll(g_cfg.fileTypes, kCatDoc) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_CAT_ZIP, HasAll(g_cfg.fileTypes, kCatZip) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_CAT_AV,  HasAll(g_cfg.fileTypes, kCatAV)  ? BST_CHECKED : BST_UNCHECKED);
        // custom = effective types minus known categories (incl. images)
        std::vector<std::wstring> known;
        MergeInto(known, kCatDoc); MergeInto(known, kCatZip);
        MergeInto(known, kCatAV);  MergeInto(known, kCatImg);
        std::wstring custom;
        for (auto& e : g_cfg.fileTypes) {
            bool isKnown = false;
            for (auto& k : known) if (e == k) { isKnown = true; break; }
            if (!isKnown) { if (!custom.empty()) custom += L", "; custom += e; }
        }
        SetDlgItemTextW(dlg, IDC_SET_CUSTOM, custom.c_str());
        SetDlgItemTextW(dlg, IDC_SET_HOTKEY, g_cfg.hotkeyText.c_str());
        CheckDlgButton(dlg, IDC_SET_RECSTART, g_cfg.recordOnStart ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_QUIET, g_quiet ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_AUTOHIDE, g_autoHide ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_PERSIST, g_persistOn ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_SET_UNLIMITED, g_persistUnlimited ? BST_CHECKED : BST_UNCHECKED);
        wchar_t me[16]; swprintf_s(me, 16, L"%u", g_persistMax);
        SetDlgItemTextW(dlg, IDC_SET_MAXENT, me);
        EnableWindow(GetDlgItem(dlg, IDC_SET_MAXENT), !g_persistUnlimited);
        CheckDlgButton(dlg, IDC_SET_AUTORUN, GetAutoStart() ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_SET_HISTDIR, g_cfg.persistDir.c_str());
        EnableWindow(GetDlgItem(dlg, IDC_SET_WIPE), Persist_HasData());
        return TRUE;
    }
    case WM_NOTIFY:
        if (((NMHDR*)lParam)->idFrom == IDC_SET_TAB && ((NMHDR*)lParam)->code == TCN_SELCHANGE) {
            SettingsSelectTab(dlg, TabCtrl_GetCurSel(g_setTab));
            return TRUE;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL) { EndDialog(dlg, IDCANCEL); return TRUE; }
        if (LOWORD(wParam) == IDC_SET_UNLIMITED) {
            EnableWindow(GetDlgItem(dlg, IDC_SET_MAXENT),
                         IsDlgButtonChecked(dlg, IDC_SET_UNLIMITED) != BST_CHECKED);
            return TRUE;
        }
        if (LOWORD(wParam) == IDC_SET_WIPE) {
            size_t live = Persist_LiveCount();
            if (live == 0) { EnableWindow(GetDlgItem(dlg, IDC_SET_WIPE), FALSE); return TRUE; }
            wchar_t msg[256];
            swprintf_s(msg, 256, L"删除硬盘上已保存的 %zu 条历史？当前列表里的记录会保留在内存，此操作不可撤销。", live);
            if (MessageBoxW(dlg, msg, CLIPDOCK_NAME, MB_YESNO | MB_ICONWARNING) == IDYES) {
                Persist_WipeAll();
                TrayTipEx(CLIPDOCK_NAME, L"已删除硬盘上保存的历史", false);
                EnableWindow(GetDlgItem(dlg, IDC_SET_WIPE), FALSE);
            }
            return TRUE;
        }
        if (LOWORD(wParam) == IDC_SET_HDIRBROWSE) {
            wchar_t path[MAX_PATH] = L"";
            BROWSEINFOW bi{}; bi.hwndOwner = dlg; bi.lpszTitle = L"选择历史存放位置";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            bi.pszDisplayName = path;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t full[MAX_PATH];
                if (SHGetPathFromIDListW(pidl, full)) SetDlgItemTextW(dlg, IDC_SET_HISTDIR, full);
                CoTaskMemFree(pidl);
            }
            return TRUE;
        }
        if (LOWORD(wParam) == IDOK) {
            wchar_t mb[16]{};
            GetDlgItemTextW(dlg, IDC_SET_IMAGEMB, mb, 16);
            int v = _wtoi(mb);
            if (v < 16 || v > 512) {
                SettingsSelectTab(dlg, 0);
                MessageBoxW(dlg, L"图片上限请输入 16 到 512 之间的整数（MiB）。", CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            std::vector<std::wstring> types;
            if (IsDlgButtonChecked(dlg, IDC_SET_CAT_DOC) == BST_CHECKED) MergeInto(types, kCatDoc);
            if (IsDlgButtonChecked(dlg, IDC_SET_CAT_ZIP) == BST_CHECKED) MergeInto(types, kCatZip);
            if (IsDlgButtonChecked(dlg, IDC_SET_CAT_AV)  == BST_CHECKED) MergeInto(types, kCatAV);
            MergeInto(types, kCatImg); // image fallback references stay available
            wchar_t cust[512]{};
            GetDlgItemTextW(dlg, IDC_SET_CUSTOM, cust, 512);
            MergeInto(types, cust);
            std::wstring joined;
            for (size_t i = 0; i < types.size(); i++) { if (i) joined += L","; joined += types[i]; }
            wchar_t hk[64]{};
            GetDlgItemTextW(dlg, IDC_SET_HOTKEY, hk, 64);
            UINT nm = 0, nv = 0;
            if (!ParseHotkey(hk, nm, nv)) {
                SettingsSelectTab(dlg, 0);
                MessageBoxW(dlg, L"快捷键无法识别。示例：ctrl+shift+v、alt+space、ctrl+alt+f9",
                            CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            bool recStart = IsDlgButtonChecked(dlg, IDC_SET_RECSTART) == BST_CHECKED;
            bool quiet = IsDlgButtonChecked(dlg, IDC_SET_QUIET) == BST_CHECKED;
            bool autoHide = IsDlgButtonChecked(dlg, IDC_SET_AUTOHIDE) == BST_CHECKED;
            bool persist = IsDlgButtonChecked(dlg, IDC_SET_PERSIST) == BST_CHECKED;
            bool unlimited = IsDlgButtonChecked(dlg, IDC_SET_UNLIMITED) == BST_CHECKED;
            bool autorun = IsDlgButtonChecked(dlg, IDC_SET_AUTORUN) == BST_CHECKED;
            wchar_t meb[16]{};
            GetDlgItemTextW(dlg, IDC_SET_MAXENT, meb, 16);
            int maxent = _wtoi(meb);
            if (maxent < 10 || maxent > 10000) {
                SettingsSelectTab(dlg, 1);
                MessageBoxW(dlg, L"保留条数请输入 10 到 10000 之间的整数，或勾选“不限条数”。",
                            CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            // history dir: validate before anything is written
            wchar_t hdir[1024]{};
            GetDlgItemTextW(dlg, IDC_SET_HISTDIR, hdir, 1024);
            {
                std::wstring hd = hdir;
                while (!hd.empty() && (hd.back() == L' ' || hd.back() == L'\\')) hd.pop_back();
                if (hd != g_cfg.persistDir) {
                    if (!Persist_CheckDir(hd)) {
                        SettingsSelectTab(dlg, 1);
                        MessageBoxW(dlg, L"存放位置不可用：请填入可写的本地目录绝对路径（如 D:\\ClipDock历史），或留空用默认位置。",
                                    CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
                        return TRUE;
                    }
                }
                wcscpy_s(hdir, 1024, hd.c_str());
            }
            // eviction confirm: finite cap below what is already saved deletes oldest entries
            if (persist && !unlimited) {
                size_t live = g_persistOn ? Persist_LiveCount() : 0;
                if ((size_t)maxent < live) {
                    wchar_t msg[256];
                    swprintf_s(msg, 256,
                        L"新上限 %d 条少于已保存的 %zu 条。保存后将删除最旧的 %zu 条历史（不可撤销），确定？",
                        maxent, live, live - (size_t)maxent);
                    if (MessageBoxW(dlg, msg, CLIPDOCK_NAME, MB_YESNO | MB_ICONWARNING) != IDYES)
                        return TRUE; // keep everything, dialog stays open
                }
            }
            if (!WritePrivateProfileStringW(L"hotkey", L"combo", hk, g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"capture", L"record", recStart ? L"1" : L"0", g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"ui", L"quiet", quiet ? L"1" : L"0", g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"ui", L"autohide", autoHide ? L"1" : L"0", g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"limits", L"imagemb", mb, g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"files", L"types", joined.c_str(), g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"files", L"addtypes", nullptr, g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"history", L"persist", persist ? L"1" : L"0", g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"history", L"unlimited", unlimited ? L"1" : L"0", g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"history", L"maxentries", meb, g_iniPath.c_str()) ||
                !WritePrivateProfileStringW(L"history", L"dir", hdir[0] ? hdir : nullptr, g_iniPath.c_str())) {
                MessageBoxW(dlg, L"设置保存失败：无法写入程序目录下的 clipdock.ini（目录只读？）",
                            CLIPDOCK_NAME, MB_OK | MB_ICONERROR);
                return TRUE;
            }
            // live apply: hotkey re-register (restore old on failure)
            UnregisterHotKey(g_mon, 1);
            if (!RegisterHotKey(g_mon, 1, nm | MOD_NOREPEAT, nv)) {
                RegisterHotKey(g_mon, 1, g_cfg.hotkeyMods | MOD_NOREPEAT, g_cfg.hotkeyVk);
                MessageBoxW(dlg, L"新快捷键被系统占用，已保留原快捷键（设置已写入，重启后重试）。",
                            CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
            } else {
                g_cfg.hotkeyMods = nm; g_cfg.hotkeyVk = nv;
            }
            g_cfg.hotkeyText = hk;
            g_cfg.recordOnStart = recStart;
            g_quiet = quiet; g_cfg.quiet = quiet;
            g_autoHide = autoHide; g_cfg.autoHide = autoHide;
            // 0.3.0: autorun registry (HKCU Run); failure warns, does not block other settings
            if (autorun != GetAutoStart() && !SetAutoStart(autorun))
                MessageBoxW(dlg, L"开机自启设置失败：当前用户注册表不可写。", CLIPDOCK_NAME, MB_OK | MB_ICONWARNING);
            g_cfg.autoStart = autorun;
            // 0.3.0: persistence live apply
            {
                bool wasOn = g_persistOn;
                bool dirChanged = g_cfg.persistDir != hdir;
                g_persistOn = persist; g_persistUnlimited = unlimited; g_persistMax = (unsigned)maxent;
                g_cfg.persist = persist; g_cfg.persistUnlimited = unlimited; g_cfg.persistMax = (unsigned)maxent;
                g_cfg.persistDir = hdir;
                if (persist && dirChanged) {
                    // switch the view to the new store; the old store is left untouched on disk
                    g_history.Clear();
                    PersistConfig pc{true, unlimited, (unsigned)maxent, g_cfg.persistDir};
                    Persist_Init(pc);
                    g_history.AppendRestored(Persist_LoadMeta(0, 500));
                    RefreshList();
                } else if (persist && !wasOn) {
                    PersistConfig pc{true, unlimited, (unsigned)maxent, g_cfg.persistDir};
                    Persist_Init(pc);
                    for (auto rit = g_history.Items().rbegin(); rit != g_history.Items().rend(); ++rit)
                        Persist_Save(*rit);   // backfill the current session
                }
                // turning persist OFF only stops new writes; disk history is kept untouched.
                if (persist && !unlimited) {
                    size_t live = Persist_LiveCount();
                    if (live > (size_t)maxent) Persist_EvictOldest(live - (size_t)maxent);
                    RefreshList(); // window may lose disk-evicted payloads; view stays consistent
                }
            }
            if (g_autoHideChk) SendMessageW(g_autoHideChk, BM_SETCHECK,
                                            g_autoHide ? BST_CHECKED : BST_UNCHECKED, 0);
            ApplyImageCapMiB((unsigned)v);           // live apply, no restart
            g_cfg.imageCapMiB = (unsigned)v;
            g_cfg.fileTypes = types;
            TrayTip(CLIPDOCK_NAME, L"设置已保存并生效");
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// ---- list window ----
// 0.3.0: page older persisted entries into the RAM window (metadata only).
static void AppendOlderPage() {
    static bool s_noMore = false;
    if (g_history.Items().empty()) { s_noMore = false; return; } // after Clear: allow re-page
    if (!g_persistOn || s_noMore) return;
    uint64_t oldest = g_history.Items().back().id;
    auto page = Persist_LoadMeta(oldest, 300);
    if (page.empty()) { s_noMore = true; return; }
    size_t n = page.size();
    g_history.AppendRestored(std::move(page));
    // mirror RefreshList's row creation for the appended tail only (keeps scroll)
    const auto& items = g_history.Items();
    for (size_t i = items.size() - n; i < items.size(); i++) {
        LRESULT row = SendMessageW(g_listBox, LB_ADDSTRING, 0, (LPARAM)L"");
        SendMessageW(g_listBox, LB_SETITEMDATA, row, (LPARAM)items[i].id);
    }
}

static LRESULT CALLBACK ListWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_listBox = CreateWindowExW(0, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_OWNERDRAWVARIABLE | LBS_NOTIFY | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
            0, 0, 100, 100, hwnd, (HMENU)(INT_PTR)1001, g_inst, nullptr);
        g_oldLbProc = (WNDPROC)SetWindowLongPtrW(g_listBox, GWLP_WNDPROC, (LONG_PTR)LbProc);
        SendMessageW(g_listBox, WM_SETFONT, (WPARAM)g_font, TRUE);
        g_emptyLabel = CreateWindowExW(0, L"STATIC",
            L"暂无记录\n\n复制文本或截图后会出现在这里。\n图片条目可直接拖出为 PNG 文件。",
            WS_CHILD | SS_CENTER, 0, LIST_HEADER_H + 40, 380, 160, hwnd, nullptr, g_inst, nullptr);
        SendMessageW(g_emptyLabel, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        g_setBtn = CreateWindowExW(0, L"BUTTON", L"设置",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            330, 4, 52, 22, hwnd, (HMENU)(INT_PTR)IDC_SETBTN, g_inst, nullptr);
        SendMessageW(g_setBtn, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        g_recChk = CreateWindowExW(0, L"BUTTON", L"记录",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            120, 4, 56, 22, hwnd, (HMENU)(INT_PTR)IDC_RECCHECK, g_inst, nullptr);
        SendMessageW(g_recChk, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        SendMessageW(g_recChk, BM_SETCHECK, g_recording ? BST_CHECKED : BST_UNCHECKED, 0);
        g_autoHideChk = CreateWindowExW(0, L"BUTTON", L"用后收起",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            210, 4, 76, 22, hwnd, (HMENU)(INT_PTR)IDC_AUTOHIDE, g_inst, nullptr);
        SendMessageW(g_autoHideChk, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        g_pinBtn = CreateWindowExW(0, L"BUTTON", L"置顶",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
            292, 4, 56, 22, hwnd, (HMENU)(INT_PTR)IDC_PINBTN, g_inst, nullptr);
        SendMessageW(g_pinBtn, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        SendMessageW(g_pinBtn, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_autoHideChk, BM_SETCHECK, g_autoHide ? BST_CHECKED : BST_UNCHECKED, 0);
        g_hideBtn = CreateWindowExW(0, L"BUTTON", L"收起",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            360, 4, 52, 22, hwnd, (HMENU)(INT_PTR)IDC_HIDEBTN, g_inst, nullptr);
        SendMessageW(g_hideBtn, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        SetTimer(hwnd, TIMER_PAGE, 700, nullptr); // scroll-to-bottom paging (persist mode)
        RefreshList();
        return 0;
    }
    case WM_TIMER:
        if (wParam == TIMER_PAGE && g_persistOn && g_listBox) {
            LRESULT count = SendMessageW(g_listBox, LB_GETCOUNT, 0, 0);
            if (count > 0) {
                LRESULT top = SendMessageW(g_listBox, LB_GETTOPINDEX, 0, 0);
                RECT rc; SendMessageW(g_listBox, LB_GETITEMRECT, count - 1, (LPARAM)&rc);
                RECT cl; GetClientRect(g_listBox, &cl);
                LRESULT perPage = std::max<LRESULT>(1, cl.bottom / 30);
                if (top + perPage >= count - 1) AppendOlderPage();
            }
            return 0;
        }
        break;
    case WM_SIZE:
        if (g_listBox) {
            RECT rc; GetClientRect(hwnd, &rc);
            MoveWindow(g_listBox, 0, LIST_HEADER_H, rc.right, rc.bottom - LIST_HEADER_H, TRUE);
            MoveWindow(g_emptyLabel, 0, LIST_HEADER_H + (rc.bottom - LIST_HEADER_H - 160) / 2, rc.right, 160, TRUE);
            if (g_pinBtn) {
                MoveWindow(g_recChk, rc.right - 330, 4, 56, 22, TRUE);
                MoveWindow(g_autoHideChk, rc.right - 272, 4, 76, 22, TRUE);
                MoveWindow(g_pinBtn, rc.right - 194, 4, 56, 22, TRUE);
                MoveWindow(g_setBtn, rc.right - 130, 4, 52, 22, TRUE);
                MoveWindow(g_hideBtn, rc.right - 60, 4, 52, 22, TRUE);
            }
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        RECT hdr{0, 0, rc.right, LIST_HEADER_H};
        HBRUSH hb = CreateSolidBrush(RGB(246, 247, 249));
        FillRect(dc, &hdr, hb); DeleteObject(hb);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(222, 226, 230));
        HPEN op = (HPEN)SelectObject(dc, pen);
        MoveToEx(dc, 0, LIST_HEADER_H - 1, nullptr); LineTo(dc, rc.right, LIST_HEADER_H - 1);
        SelectObject(dc, op); DeleteObject(pen);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(90, 96, 104));
        RECT tr{12, 0, 180, LIST_HEADER_H};
        HFONT of = (HFONT)SelectObject(dc, g_fontSmall);
        DrawTextW(dc, L"最近记录", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT* mi = (MEASUREITEMSTRUCT*)lParam;
        if (mi->CtlID == 1001) { mi->itemHeight = 46; return TRUE; }
        break;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* di = (DRAWITEMSTRUCT*)lParam;
        if (di->CtlID != 1001 || di->itemID == (UINT)-1) break;
        uint64_t id = (uint64_t)di->itemData;
        const Item* it = g_history.Get(id);
        HDC dc = di->hDC;
        RECT rc = di->rcItem;
        bool sel = (di->itemState & ODS_SELECTED) != 0;
        HBRUSH bg = CreateSolidBrush(sel ? RGB(0, 120, 215) : RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        if (!sel) {
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(238, 240, 242));
            HPEN op = (HPEN)SelectObject(dc, pen);
            MoveToEx(dc, 52, rc.bottom - 1, nullptr); LineTo(dc, rc.right, rc.bottom - 1);
            SelectObject(dc, op); DeleteObject(pen);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, sel ? RGB(255, 255, 255) : RGB(30, 30, 30));
        RECT textRc = rc; textRc.left = 52; textRc.top += 5; textRc.right -= 74;
        if (it) {
            if (it->isImage && !it->rgba.empty()) {
                // thumbnail, max 40x40 keeping aspect
                double scale = std::min(40.0 / it->w, 40.0 / it->h);
                int tw = std::max(1, (int)(it->w * scale)), th = std::max(1, (int)(it->h * scale));
                int tx = 6 + (40 - tw) / 2, ty = rc.top + 3 + (40 - th) / 2;
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
                bmi.bmiHeader.biWidth = it->w; bmi.bmiHeader.biHeight = -it->h;
                bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                StretchDIBits(dc, tx, ty, tw, th, 0, 0, it->w, it->h,
                              it->rgba.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                HPEN pen = CreatePen(PS_SOLID, 1, sel ? RGB(160, 200, 235) : RGB(205, 210, 216));
                HPEN op = (HPEN)SelectObject(dc, pen);
                HBRUSH nb = (HBRUSH)GetStockObject(NULL_BRUSH);
                HBRUSH ob = (HBRUSH)SelectObject(dc, nb);
                Rectangle(dc, 5, rc.top + 2, 47, rc.top + 44);
                SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(pen);
            } else if (it->isFile) {
                RECT chip{6, rc.top + 7, 46, rc.top + 39};
                HBRUSH cb = CreateSolidBrush(sel ? RGB(255, 255, 255) : RGB(190, 130, 40));
                FillRect(dc, &chip, cb); DeleteObject(cb);
                SetTextColor(dc, sel ? RGB(150, 100, 25) : RGB(255, 255, 255));
                DrawTextW(dc, L"F", 1, &chip, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SetTextColor(dc, sel ? RGB(255, 255, 255) : RGB(30, 30, 30));
            } else if (!it->isImage) {
                // text glyph block
                RECT chip{6, rc.top + 7, 46, rc.top + 39};
                HBRUSH cb = CreateSolidBrush(sel ? RGB(255, 255, 255) : RGB(60, 150, 110));
                FillRect(dc, &chip, cb); DeleteObject(cb);
                SetTextColor(dc, sel ? RGB(0, 90, 160) : RGB(255, 255, 255));
                DrawTextW(dc, L"T", 1, &chip, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SetTextColor(dc, sel ? RGB(255, 255, 255) : RGB(30, 30, 30));
            }
            std::wstring p = PreviewOf(*it);
            HFONT old = (HFONT)SelectObject(dc, g_font);
            DrawTextW(dc, p.c_str(), (int)p.size(), &textRc, DT_LEFT | DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, old);
            // time, right aligned
            std::wstring t = RelTimeText(it->localTime);
            RECT trc = rc; trc.right -= 8; trc.top += 5;
            HFONT olds = (HFONT)SelectObject(dc, g_fontSmall);
            SetTextColor(dc, sel ? RGB(220, 235, 250) : RGB(130, 130, 130));
            DrawTextW(dc, t.c_str(), (int)t.size(), &trc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, olds);
        }
        return TRUE;
    }
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id == IDC_PINBTN) {
            g_pinned = SendMessageW(g_pinBtn, BM_GETCHECK, 0, 0) == BST_CHECKED;
            SetWindowPos(hwnd, g_pinned ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            return 0;
        }
        if (id == IDC_AUTOHIDE) {
            g_autoHide = SendMessageW(g_autoHideChk, BM_GETCHECK, 0, 0) == BST_CHECKED;
            return 0;
        }
        if (id == IDC_HIDEBTN) { HideListWindow(); return 0; }
        if (id == IDC_SETBTN) {
            DialogBoxParamW(g_inst, MAKEINTRESOURCEW(IDD_SETTINGS), hwnd, SettingsProc, 0);
            return 0;
        }
        if (id == IDC_RECCHECK) {
            g_recording = SendMessageW(g_recChk, BM_GETCHECK, 0, 0) == BST_CHECKED;
            UpdateTray();
            TrayTip(CLIPDOCK_NAME, g_recording ? L"已开始记录剪贴板" : L"已暂停记录；现有记录仍在内存中");
            return 0;
        }
        switch (id) {
        case IDM_REUSE:  { uint64_t iid = SelectedItemId(); if (iid) ReuseItem(iid); return 0; }
        case IDM_SAVEAS: { uint64_t iid = SelectedItemId(); if (iid) SaveItemAs(iid); return 0; }
        case IDM_DELITEM: { uint64_t iid = SelectedItemId(); if (iid) { g_history.Remove(iid); RefreshList(); } return 0; }
        case IDM_CLEARALL: {
            if (g_persistOn && Persist_HasData()) {
                wchar_t msg[256];
                swprintf_s(msg, 256, L"同时删除硬盘上已保存的 %llu 条历史？此操作不可撤销。",
                           (unsigned long long)Persist_LiveCount());
                if (MessageBoxW(g_listWnd, msg, CLIPDOCK_NAME, MB_YESNO | MB_ICONWARNING) != IDYES) return 0;
                Persist_WipeAll();
            }
            g_history.Clear(); RefreshList(); return 0;
        }
        }
        break;
    }
    case WM_CONTEXTMENU: {
        if ((HWND)wParam == g_listBox) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, IDM_REUSE, L"放回剪贴板");
            uint64_t iid = SelectedItemId();
            const Item* it = g_history.Get(iid);
            if (it && it->isImage) AppendMenuW(m, MF_STRING, IDM_SAVEAS, L"另存为 PNG…");
            else if (it && !it->isFile) AppendMenuW(m, MF_STRING, IDM_SAVEAS, L"另存为文本…");
            AppendMenuW(m, MF_STRING, IDM_DELITEM, L"删除此条");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, IDM_CLEARALL, L"清空全部记录");
            SetForegroundWindow(hwnd);
            TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(m);
            return 0;
        }
        break;
    }
    case WM_CLOSE: HideListWindow(); return 0;
    case WM_KEYDOWN: if (wParam == VK_ESCAPE) { HideListWindow(); return 0; } break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ToggleListWindow() {
    if (!g_listWnd) return;
    BOOL vis = IsWindowVisible(g_listWnd);
    if (vis) { HideListWindow(); return; }
    RefreshList();
    // place near cursor, clamped to the monitor's work area
    POINT pt; GetCursorPos(&pt);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    RECT wrc; GetWindowRect(g_listWnd, &wrc);
    int w = (int)(wrc.right - wrc.left), h = (int)(wrc.bottom - wrc.top);
    int x = pt.x - w / 2, y = pt.y - h - 24;
    if (y < mi.rcWork.top) y = pt.y + 24;
    if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y + h > mi.rcWork.bottom) y = mi.rcWork.bottom - h;
    MoveWindow(g_listWnd, x, y, w, h, TRUE);
    ShowWindow(g_listWnd, SW_SHOW);
    SetForegroundWindow(g_listWnd);
    SetFocus(g_listBox);
    if (SendMessageW(g_listBox, LB_GETCOUNT, 0, 0) > 0)
        SendMessageW(g_listBox, LB_SETCURSEL, 0, 0);
}

static void ShowTrayMenu() {
    HMENU m = CreatePopupMenu();
    std::wstring show = L"最近记录 (" + g_cfg.hotkeyText + L")";
    AppendMenuW(m, MF_STRING, IDM_SHOWLIST, show.c_str());
    AppendMenuW(m, MF_STRING, IDM_TOGGLE, g_recording ? L"暂停记录" : L"开始记录");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_CLEANTMP, L"清理临时文件");
    AppendMenuW(m, MF_STRING, IDM_ABOUT, L"关于 ClipDock");
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");
    SetMenuDefaultItem(m, IDM_SHOWLIST, FALSE);
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(g_mon);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_mon, nullptr);
    DestroyMenu(m);
}

static void ShowAbout() {
    MessageBoxW(g_mon,
        L"ClipDock 剪贴坞 " CLIPDOCK_VERSION L"（内部测试版）\n作者：Don\n\n"
        L"· 本地运行：不联网、无遥测、不写内容日志\n"
        L"· 记录仅保存在内存，退出或清空即丢弃\n"
        L"· 仅拖出或另存时才写临时文件，30 分钟后自动清理\n"
        L"· 无法识别密码或令牌：复制敏感内容前请先暂停记录",
        L"关于 ClipDock", MB_OK | MB_ICONINFORMATION);
}

static void DoExit() {
    tempfiles::Sweep();             // expired only; retained files handled next launch
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    PostQuitMessage(0);
}

// ---- monitor window ----
static LRESULT CALLBACK MonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_taskbarCreated) {
        g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        UpdateTray();
        return 0;
    }
    switch (msg) {
    case WM_CLIPBOARDUPDATE: OnClipboardUpdate(); return 0;
    case WM_HOTKEY: ToggleListWindow(); return 0;
    case WM_SHOWLIST: if (!IsWindowVisible(g_listWnd)) ToggleListWindow(); return 0;
    case WM_TIMER:
        if (wParam == TIMER_SWEEP) tempfiles::Sweep();
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wParam == WTS_SESSION_LOCK) { g_autoLocked = true; UpdateTray(); }
        if (wParam == WTS_SESSION_UNLOCK) { g_autoLocked = false; UpdateTray(); }
        return 0;
    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP || lParam == NIN_BALLOONCLICK) ToggleListWindow();
        else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) ShowTrayMenu();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDM_SHOWLIST: ToggleListWindow(); return 0;
        case IDM_TOGGLE:
            g_recording = !g_recording;
            if (g_recChk) SendMessageW(g_recChk, BM_SETCHECK, g_recording ? BST_CHECKED : BST_UNCHECKED, 0);
            UpdateTray();
            TrayTip(CLIPDOCK_NAME, g_recording ? L"已开始记录剪贴板" : L"已暂停记录；现有记录仍在内存中");
            return 0;
        case IDM_CLEANTMP: tempfiles::CleanAll(); TrayTip(CLIPDOCK_NAME, L"临时文件已清理"); return 0;
        case IDM_ABOUT: ShowAbout(); return 0;
        case IDM_EXIT: DoExit(); return 0;
        }
        break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = inst;
    OleInitialize(nullptr);            // OLE for DoDragDrop; WIC works under it
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&icc);

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeDir = exePath;
    exeDir = exeDir.substr(0, exeDir.find_last_of(L"\\/"));
    g_cfg = LoadConfig(exeDir);
    g_iniPath = exeDir + L"\\clipdock.ini";

    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_fontSmall = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_iconOn = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    g_iconOff = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP_PAUSED), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (!g_iconOn) g_iconOn = LoadIconW(nullptr, IDI_APPLICATION);
    if (!g_iconOff) g_iconOff = g_iconOn;

    tempfiles::Init();
    bool wicOk = WicPngAvailable();
    g_recording = g_cfg.recordOnStart;
    g_quiet = g_cfg.quiet;
    g_autoHide = g_cfg.autoHide;
    if (g_cfg.imageCapMiB) ApplyImageCapMiB(g_cfg.imageCapMiB);

    // 0.3.0: opt-in local history persistence
    g_persistOn = g_cfg.persist; g_persistUnlimited = g_cfg.persistUnlimited; g_persistMax = g_cfg.persistMax;
    bool g_persistRestored = false;
    if (g_persistOn) {
        PersistConfig pc{true, g_persistUnlimited, g_persistMax, g_cfg.persistDir};
        Persist_Init(pc);
        auto restored = Persist_LoadMeta(0, 500);
        g_persistRestored = !restored.empty();
        g_history.AppendRestored(std::move(restored));
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MonProc; wc.hInstance = inst; wc.lpszClassName = L"ClipDockMon";
    RegisterClassExW(&wc);
    g_mon = CreateWindowExW(0, L"ClipDockMon", L"ClipDockMon", WS_OVERLAPPED,
                            0, 0, 0, 0, nullptr, nullptr, inst, nullptr);

    WNDCLASSEXW lc{sizeof(lc)};
    lc.lpfnWndProc = ListWndProc; lc.hInstance = inst; lc.lpszClassName = L"ClipDockList";
    lc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    lc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&lc);
    g_listWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"ClipDockList",
                                L"ClipDock",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
                                CW_USEDEFAULT, 0, 470, 340, nullptr, nullptr, inst, nullptr);

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    AddClipboardFormatListener(g_mon);
    WTSRegisterSessionNotification(g_mon, NOTIFY_FOR_THIS_SESSION);
    g_lastSeq = CurrentClipboardSeq();

    if (!RegisterHotKey(g_mon, 1, g_cfg.hotkeyMods | MOD_NOREPEAT, g_cfg.hotkeyVk))
        g_hotkeyWarned = true;   // surfaced after tray appears

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_mon;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = g_iconOff;
    swprintf_s(g_nid.szTip, 128, L"%s 剪贴坞 - 已暂停", CLIPDOCK_NAME);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    UpdateTray();

    SetTimer(g_mon, TIMER_SWEEP, 60000, nullptr);

    if (!wicOk) TrayTipEx(CLIPDOCK_NAME, L"未找到系统 PNG 组件（WIC）：图片拖出不可用，文本记录不受影响", true);
    if (g_persistOn && Persist_Stat().writePaused)
        TrayTipEx(CLIPDOCK_NAME, L"磁盘空间不足：新记录只存在内存，退出后不会保留；已保存的历史不受影响", true);
    if (g_persistRestored) RefreshList();
    if (g_hotkeyWarned)
        TrayTipEx(CLIPDOCK_NAME, L"快捷键被占用：请编辑程序旁的 clipdock.ini 换键，或从托盘菜单打开最近记录", true);
    if (!g_recording) TrayTip(CLIPDOCK_NAME, L"记录默认关闭。右键托盘图标选择“开始记录”后生效。");

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    UnregisterHotKey(g_mon, 1);
    RemoveClipboardFormatListener(g_mon);
    WTSUnRegisterSessionNotification(g_mon);
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    tempfiles::Sweep();
    DeleteObject(g_font); DeleteObject(g_fontSmall);
    OleUninitialize();
    return 0;
}
