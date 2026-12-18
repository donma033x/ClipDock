#include "common.h"

uint64_t FnvaHash(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

std::wstring NowShortText() {
    wchar_t b[16];
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, b, 16);
    return b;
}

std::wstring RelTimeText(const SYSTEMTIME& st) {
    FILETIME ft, now; SystemTimeToFileTime(&st, &ft);
    SYSTEMTIME s; GetLocalTime(&s); SystemTimeToFileTime(&s, &now);
    ULARGE_INTEGER a{ft.dwLowDateTime, ft.dwHighDateTime}, b2{now.dwLowDateTime, now.dwHighDateTime};
    if (b2.QuadPart <= a.QuadPart) return L"刚刚";
    uint64_t sec = (b2.QuadPart - a.QuadPart) / 10000000ull;
    wchar_t b[64];
    if (sec < 60)      swprintf_s(b, 64, L"刚刚");
    else if (sec < 3600)   swprintf_s(b, 64, L"%u 分钟前", (unsigned)(sec / 60));
    else if (sec < 86400)  swprintf_s(b, 64, L"%u 小时前", (unsigned)(sec / 3600));
    else                   swprintf_s(b, 64, L"%u 天前",   (unsigned)(sec / 86400));
    return b;
}

size_t g_maxImgBytes   = 128ull * 1024 * 1024;
size_t g_maxTotalBytes = 256ull * 1024 * 1024;

void ApplyImageCapMiB(unsigned mib) {
    if (mib < 16) mib = 16;
    if (mib > 512) mib = 512;
    g_maxImgBytes = (size_t)mib * 1024 * 1024;
    size_t total = 2 * g_maxImgBytes;
    if (total < 128ull * 1024 * 1024) total = 128ull * 1024 * 1024;
    if (total > 1024ull * 1024 * 1024) total = 1024ull * 1024 * 1024;
    g_maxTotalBytes = total;
}

std::wstring FormatSize(uint64_t bytes) {
    wchar_t b[48];
    if (bytes >= 1024ull * 1024 * 1024) swprintf_s(b, 48, L"%.1f GB", bytes / 1073741824.0);
    else if (bytes >= 1024ull * 1024)   swprintf_s(b, 48, L"%.1f MB", bytes / 1048576.0);
    else if (bytes >= 1024)             swprintf_s(b, 48, L"%llu KB", (unsigned long long)(bytes / 1024));
    else                                swprintf_s(b, 48, L"%llu B", (unsigned long long)bytes);
    return b;
}
