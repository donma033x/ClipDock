// ClipDock - opt-in local history persistence. Original code.
//
// Layout (under %LOCALAPPDATA%\ClipDock\history):
//   index.log   UTF-8 append-only log, one entry per line:
//                 A\t<id>\t<T|I|F>\t<created-filetime-hex>\t<hash-hex>\t<w>\t<h>\t<filesize>\t<payload>\n
//                 D\t<id>\n                       tombstone (evicted/removed)
//               payload: T = escaped text preview (first ~120 chars)
//                        I = empty (dimensions in w/h)
//                        F = escaped absolute path of the original file
//   blobs\<id>.txt   text payload, UTF-16LE
//   blobs\<id>.png   image payload (PNG, 32bpp BGRA source)
//
// Crash safety: blob is written tmp+rename BEFORE its index line is appended.
// An index line whose blob is missing is skipped at load (partial write).
// A blob with no index line is an orphan and is swept at startup.
// Eviction/removal only deletes files and appends tombstones; it never rewrites
// the log in place. The log is compacted (tmp+rename) at startup when large.
#pragma once
#include "common.h"

struct PersistConfig {
    bool enabled = false;       // [history] persist=1, default off (privacy)
    bool unlimited = false;     // [history] unlimited=1
    unsigned maxEntries = 200;  // [history] maxentries=N (clamped 10..10000)
    std::wstring dir;           // [history] dir= custom store; empty = %LOCALAPPDATA%\ClipDock\history
};

// Point the store at cfg.dir (or default) before Init/Save/Load calls.
void Persist_SetDir(const std::wstring& customDir);
// Validate a user-chosen store directory: create it (recursively) and probe-write.
// Never deletes anything. False = refuse the setting.
bool Persist_CheckDir(const std::wstring& dir);

struct PersistStat {
    size_t liveEntries = 0;     // entries currently on disk (after tombstones)
    bool writePaused = false;   // low/full disk: saving paused, memory-only
};

void Persist_Init(const PersistConfig& cfg);   // call once at startup (loads dir, sweeps orphans, compacts)
const PersistStat& Persist_Stat();

// Directory helpers
std::wstring Persist_Dir();                     // ...\ClipDock\history (created on demand)
bool Persist_HasData();                         // any live entries on disk

// Save one entry. Returns false when saving is paused or the write failed;
// the in-memory entry is unaffected (caller keeps it memory-only).
bool Persist_Save(const Item& it);

// Load metadata of the newest `count` live entries older than `beforeId`
// (beforeId=0 = start from the newest). Items come back with partial=true:
// text entries carry only the preview; images carry no pixels; files carry
// the path. Newest-first, ready to append to the history window.
std::vector<Item> Persist_LoadMeta(uint64_t beforeId, size_t count);

// Fill in the full payload of a partial item from its blob. False = blob gone.
bool Persist_LoadContent(Item& it);

// Delete the oldest `n` live entries from disk (FIFO eviction, finite mode).
void Persist_EvictOldest(size_t n);
// Delete one entry (user removed it from the list).
void Persist_DeleteOne(uint64_t id);
// Delete EVERYTHING on disk (explicit, separately-confirmed wipe). Returns deleted count.
size_t Persist_WipeAll();

// Count of live entries on disk (scans index; cached).
size_t Persist_LiveCount();
