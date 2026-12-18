// ClipDock - in-memory history store with plan limits. Original code.
#pragma once
#include "common.h"

// Plan limits (reviewed plan section 03); image/total caps user-adjustable since 0.2.0
static const size_t HIST_MAX_ITEMS     = 30;
static const size_t HIST_MAX_TOTAL     = 64ull * 1024 * 1024;  // legacy default total
static const size_t HIST_MAX_TEXT      = 256ull * 1024;        // 256 KiB
static const size_t HIST_MAX_IMG_BYTES = 32ull * 1024 * 1024;  // legacy default, superseded below

// Runtime caps (0.2.0): defaults 128 MiB decoded per image, 256 MiB total.
// Set from clipdock.ini [limits] imagemb=N (clamped 16..512); total = max(2x image, 128 MiB).
extern size_t g_maxImgBytes;
extern size_t g_maxTotalBytes;
void ApplyImageCapMiB(unsigned mib); // clamps and derives the total cap

// 0.3.0 local persistence state (mirrors [history] ini; set in main)
extern bool g_persistOn;
extern bool g_persistUnlimited;
extern unsigned g_persistMax;

enum class AddResult { Added, Duplicate, TooBig, Empty };

class History {
public:
    AddResult Add(Item it, size_t* outBytesSkipped = nullptr);
    void AppendRestored(std::vector<Item> restored); // persisted entries, newest-first, partial
    const std::deque<Item>& Items() const { return items_; }
    const Item* Get(uint64_t id) const;
    bool Remove(uint64_t id);
    void Clear();
    size_t TotalBytes() const { return totalBytes_; }
private:
    std::deque<Item> items_;   // newest first
    size_t totalBytes_ = 0;
    uint64_t nextId_ = 1;
    void Evict();
};

extern History g_history;
