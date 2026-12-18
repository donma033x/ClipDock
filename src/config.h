// ClipDock - tiny INI next to the EXE. Original code.
#pragma once
#include "common.h"

struct Config {
    UINT hotkeyMods = MOD_CONTROL | MOD_SHIFT; // RegisterHotKey modifiers
    UINT hotkeyVk   = 'V';
    std::wstring hotkeyText = L"Ctrl+Shift+V";
    bool recordOnStart = true;  // Start recording when launched by default.
    bool quiet = false;
    bool autoHide = false;   // reuse hides the list only when enabled
    unsigned imageCapMiB = 0; // 0 = default 128; [limits] imagemb=N
    std::vector<std::wstring> fileTypes; // lowercase extensions (no dot) tracked as file entries
    bool autoStart = false;      // HKCU Run entry (registry, not ini)
    bool persist = false;        // [history] persist=1: keep history on disk across restarts
    bool persistUnlimited = false; // [history] unlimited=1
    unsigned persistMax = 200;   // [history] maxentries=N (clamped 10..10000)
    std::wstring persistDir;     // [history] dir= custom store; empty = default under %LOCALAPPDATA%
};

Config LoadConfig(const std::wstring& exeDir); // reads clipdock.ini if present
// Parse "ctrl+shift+v" / "alt+space" style; returns false when unparseable.
bool ParseHotkey(const std::wstring& s, UINT& mods, UINT& vk);
