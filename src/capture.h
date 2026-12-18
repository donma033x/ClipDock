// ClipDock - clipboard capture and write-back. Original code.
#pragma once
#include "common.h"

// Bounded retry open: never blocks the UI beyond ~125 ms.
bool OpenClipboardRetry(HWND owner);
// Read current clipboard into an Item (text preferred? No: image first - a
// screenshot often also carries text, but the image is the payload). Returns
// false when nothing supported is present. Caller decides limits.
bool ReadClipboardImage(Item& out);
bool ReadClipboardText(Item& out);
// 0.2.0: clipboard carries copied FILES (CF_HDROP). When exactly one file is
// selected and its extension is in exts, records a reference (no content copy).
bool ReadClipboardFile(Item& out, const std::vector<std::wstring>& exts);
// 0.2.0: single copied image FILE decoded to pixels (preserves drag-as-PNG).
bool ReadClipboardImageFile(Item& out);
// Put an item back on the clipboard (reuse path). No key simulation.
bool WriteClipboardItem(const Item& it);
DWORD CurrentClipboardSeq();
