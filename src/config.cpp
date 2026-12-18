#include "config.h"
#include <cwctype>
#include <set>

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

bool ParseHotkey(const std::wstring& in, UINT& mods, UINT& vk) {
    std::wstring s = Lower(in);
    mods = 0; vk = 0;
    size_t pos = 0;
    bool gotKey = false;
    while (pos <= s.size()) {
        size_t plus = s.find(L'+', pos);
        std::wstring tok = s.substr(pos, plus == std::wstring::npos ? plus : plus - pos);
        while (!tok.empty() && tok.front() == L' ') tok.erase(tok.begin());
        while (!tok.empty() && tok.back() == L' ') tok.pop_back();
        if (tok.empty()) return false;
        if (tok == L"ctrl" || tok == L"control") mods |= MOD_CONTROL;
        else if (tok == L"shift") mods |= MOD_SHIFT;
        else if (tok == L"alt") mods |= MOD_ALT;
        else if (tok == L"win") mods |= MOD_WIN;
        else if (gotKey) return false;             // second key token
        else {
            gotKey = true;
            if (tok.size() == 1) {                 // letter/digit
                wchar_t c = towupper(tok[0]);
                if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) vk = c;
                else return false;
            } else if (tok == L"space") vk = VK_SPACE;
            else if (tok.size() >= 2 && tok[0] == L'f') { // f1..f24
                int n = _wtoi(tok.c_str() + 1);
                if (n < 1 || n > 24) return false;
                vk = VK_F1 + n - 1;
            } else return false;
        }
        if (plus == std::wstring::npos) break;
        pos = plus + 1;
    }
    return gotKey && mods != 0;
}

Config LoadConfig(const std::wstring& exeDir) {
    Config c;
    std::wstring ini = exeDir + L"\\clipdock.ini";
    wchar_t buf[128];
    if (GetPrivateProfileStringW(L"hotkey", L"combo", L"", buf, 128, ini.c_str()) > 0) {
        UINT m, v;
        if (ParseHotkey(buf, m, v)) {
            c.hotkeyMods = m; c.hotkeyVk = v;
            c.hotkeyText = buf;
        }
    }
    wchar_t rb[8];
    if (GetPrivateProfileStringW(L"capture", L"record", L"", rb, 8, ini.c_str()) > 0)
        c.recordOnStart = (rb[0] == L'1' || rb[0] == L'y' || rb[0] == L'Y');
    wchar_t qb[8];
    if (GetPrivateProfileStringW(L"ui", L"quiet", L"", qb, 8, ini.c_str()) > 0)
        c.quiet = (qb[0] == L'1' || qb[0] == L'y' || qb[0] == L'Y');
    wchar_t ab[8];
    if (GetPrivateProfileStringW(L"ui", L"autohide", L"", ab, 8, ini.c_str()) > 0)
        c.autoHide = (ab[0] == L'1' || ab[0] == L'y' || ab[0] == L'Y');
    wchar_t mb[16];
    if (GetPrivateProfileStringW(L"limits", L"imagemb", L"", mb, 16, ini.c_str()) > 0) {
        int v = _wtoi(mb);
        if (v > 0) c.imageCapMiB = (unsigned)v;
    }
    // file entry types: [files] types=a,b,c replaces the default; addtypes=x,y appends
    static const wchar_t* kDefaults =
        L"txt md pdf doc docx xls xlsx ppt pptx csv rtf "
        L"zip 7z rar tar gz "
        L"mp3 wav flac mp4 mkv avi mov webm "
        L"png jpg jpeg bmp gif tif tiff webp";
    std::set<std::wstring> exts;
    auto addList = [&](const std::wstring& list) {
        std::wstring cur;
        for (wchar_t ch : list + L' ') {
            if (ch == L',' || ch == L';' || ch == L' ' || ch == L'\t') {
                if (!cur.empty()) {
                    std::wstring e = Lower(cur);
                    if (!e.empty() && e.front() == L'.') e.erase(e.begin());
                    if (!e.empty()) exts.insert(e);
                    cur.clear();
                }
            } else cur += ch;
        }
    };
    wchar_t tb[1024];
    if (GetPrivateProfileStringW(L"files", L"types", L"", tb, 1024, ini.c_str()) > 0)
        addList(tb);
    else
        addList(kDefaults);
    wchar_t at[512];
    if (GetPrivateProfileStringW(L"files", L"addtypes", L"", at, 512, ini.c_str()) > 0)
        addList(at);
    c.fileTypes.assign(exts.begin(), exts.end());
    // [history] local persistence (0.3.0, default off)
    wchar_t pb[8];
    if (GetPrivateProfileStringW(L"history", L"persist", L"", pb, 8, ini.c_str()) > 0)
        c.persist = (pb[0] == L'1' || pb[0] == L'y' || pb[0] == L'Y');
    wchar_t ub[8];
    if (GetPrivateProfileStringW(L"history", L"unlimited", L"", ub, 8, ini.c_str()) > 0)
        c.persistUnlimited = (ub[0] == L'1' || ub[0] == L'y' || ub[0] == L'Y');
    wchar_t nb[16];
    if (GetPrivateProfileStringW(L"history", L"maxentries", L"", nb, 16, ini.c_str()) > 0) {
        int v = _wtoi(nb);
        if (v > 0) c.persistMax = (unsigned)v;
    }
    if (c.persistMax < 10) c.persistMax = 10;
    if (c.persistMax > 10000) c.persistMax = 10000;
    wchar_t db[1024];
    if (GetPrivateProfileStringW(L"history", L"dir", L"", db, 1024, ini.c_str()) > 0)
        c.persistDir = db;
    return c;
}
