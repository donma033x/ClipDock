// ClipDock - temp PNG manager. Disk writes ONLY for drag-out or explicit export.
// Retention default 30 min (delayed-upload window), dir cap 64 MiB, never evict in-retention.
#pragma once
#include "common.h"
#include <map>

namespace tempfiles {

void Init();                    // resolve/create dir, sweep leftovers from crash
const std::wstring& Dir();      // resolved temp dir (empty if unavailable)

// Write an item's image as PNG; registers record. Returns path or L"" on failure.
std::wstring Materialize(const Item& it);
void   BeginDrag(const std::wstring& path);
void   EndDrag(const std::wstring& path, DWORD effect); // NONE -> try delete now
void   Sweep();                 // delete expired, non-dragging files
void   CleanAll();              // tray "clean temp files": delete all non-dragging
void   EnforceCap();            // 64 MiB over non-retained files, oldest first
size_t TrackedBytes();
// Test hooks
void   SetRetentionSecondsForTest(unsigned sec);
void   SetCapForTest(uint64_t bytes);
void   SetDirForTest(const std::wstring& dir);
std::vector<std::wstring> ListFiles(); // current *.png in dir (test evidence)

} // namespace tempfiles
