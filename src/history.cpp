#include "history.h"
#include "persist.h"
#include <algorithm>

History g_history;
bool g_persistOn = false;
bool g_persistUnlimited = false;
unsigned g_persistMax = 200;

AddResult History::Add(Item it, size_t* outBytesSkipped) {
    size_t nb = it.Bytes();
    if (nb == 0) return AddResult::Empty;
    if ((it.isImage && nb > g_maxImgBytes) || (!it.isImage && nb > HIST_MAX_TEXT)) {
        if (outBytesSkipped) *outBytesSkipped = nb;
        return AddResult::TooBig;
    }
    it.hash = FnvaHash(it.isImage ? (const void*)it.rgba.data() : (const void*)it.text.data(), nb);
    if (!items_.empty() && items_.front().hash == it.hash && items_.front().isImage == it.isImage)
        return AddResult::Duplicate;
    it.id = nextId_++;
    totalBytes_ += nb;
    items_.push_front(std::move(it));
    if (g_persistOn) {
        Persist_Save(items_.front()); // paused/failed -> stays memory-only
        if (!g_persistUnlimited) {    // disk-level FIFO, independent of the RAM window
            size_t live = Persist_Stat().liveEntries;
            if (live > g_persistMax) Persist_EvictOldest(live - g_persistMax);
        }
    }
    Evict();
    return AddResult::Added;
}

void History::AppendRestored(std::vector<Item> restored) {
    for (auto& it : restored) {
        totalBytes_ += it.Bytes();
        if (it.id >= nextId_) nextId_ = it.id + 1;
        items_.push_back(std::move(it)); // newest-first input -> keep order
    }
}

void History::Evict() {
    if (!g_persistOn) {
        while (items_.size() > HIST_MAX_ITEMS) { totalBytes_ -= items_.back().Bytes(); items_.pop_back(); }
        while (totalBytes_ > g_maxTotalBytes && items_.size() > 1) { totalBytes_ -= items_.back().Bytes(); items_.pop_back(); }
        return;
    }
    // persist on: count eviction is handled on disk (History::Add). The RAM
    // window only trims its own view; trimmed entries stay on disk and page back.
    size_t winMax = g_persistUnlimited ? 1200 : std::min<size_t>(1200, g_persistMax);
    while (items_.size() > winMax && items_.size() > 1) {
        totalBytes_ -= items_.back().Bytes();
        items_.pop_back();
    }
    // memory bound: never evict retained entries for size; free payloads instead.
    while (totalBytes_ > g_maxTotalBytes) {
        bool freed = false;
        for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
            if (it->partial || it->isFile) continue;
            if (it->isImage) {
                totalBytes_ -= it->rgba.size();
                it->rgba.clear(); it->rgba.shrink_to_fit();
                it->partial = true; freed = true;
            } else if (it->text.size() > 120) {
                totalBytes_ -= it->text.size() * sizeof(wchar_t);
                it->text.resize(120);
                totalBytes_ += it->text.size() * sizeof(wchar_t);
                it->partial = true; freed = true;
            }
            if (freed) break;
        }
        if (!freed) break; // everything left is metadata-only
    }
}

const Item* History::Get(uint64_t id) const {
    for (auto& i : items_) if (i.id == id) return &i;
    return nullptr;
}

bool History::Remove(uint64_t id) {
    for (auto it = items_.begin(); it != items_.end(); ++it)
        if (it->id == id) {
            if (g_persistOn) Persist_DeleteOne(id);
            totalBytes_ -= it->Bytes(); items_.erase(it); return true;
        }
    return false;
}

void History::Clear() { items_.clear(); totalBytes_ = 0; }
