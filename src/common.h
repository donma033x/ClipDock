// ClipDock - common types. Original code, no third-party source.
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <deque>

#define CLIPDOCK_VERSION L"0.3.0"
#define CLIPDOCK_NAME    L"ClipDock"

struct Item {
    uint64_t id = 0;
    SYSTEMTIME localTime{};
    bool isImage = false;
    bool isFile = false;            // 0.2.0: reference to an original file (no content copy)
    std::wstring text;              // text payload (UTF-16)
    std::vector<uint8_t> rgba;      // image payload, 32bpp BGRA, top-down
    int w = 0, h = 0;
    std::wstring filePath;          // isFile: absolute path of the original
    uint64_t fileSize = 0;          // isFile: size at capture time
    uint64_t hash = 0;              // FNV-1a of payload bytes (dedupe)
    bool partial = false;           // 0.3.0: metadata-only; payload lives on disk (persist)
    size_t Bytes() const {
        if (isImage) return rgba.size();
        if (isFile) return (filePath.size() + 1) * sizeof(wchar_t);
        return text.size() * sizeof(wchar_t);
    }
};

uint64_t FnvaHash(const void* data, size_t len);
std::wstring NowShortText();        // "HH:MM"
std::wstring RelTimeText(const SYSTEMTIME& st); // "x 分钟前" etc.

std::wstring FormatSize(uint64_t bytes);   // "512 KB" / "1.2 MB"
