#pragma once
#include "picture_spill.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// Read-only bytes with shared ownership. An image file's bytes go from the
// loader to the decoder and then stay as the canvas's restorable copy; with
// vectors each step copied them, and a 17-20 MB PNG needed two or three such
// blocks at once (Once Ever After, GHOST SIX: out of memory on the copy).
//
// When memory runs out, bytes nobody is using can move to the memory card
// (spill); the next data() reads them back.
class SharedBytes {
    struct Held {
        std::shared_ptr<const void> owner;          // of `first`, until spilled
        std::atomic<const uint8_t *> live{nullptr};
        std::atomic<uint8_t *> back{nullptr};       // read back from the card
        size_t size = 0;
        unsigned file = 0;                          // the card has a copy
        ~Held() {
            delete[] back.load();
            if (file) picture_spill::remove(file);
        }
        const uint8_t *get() {
            if (const uint8_t *p = live.load(std::memory_order_acquire)) return p;
            // Two threads may both read it; one copy stays. No lock: taking
            // memory here can make the other thread clean up.
            uint8_t *mine = new uint8_t[size];
            picture_spill::load(file, mine, size);
            uint8_t *none = nullptr;
            if (!back.compare_exchange_strong(none, mine)) {
                delete[] mine;
                mine = none;
            }
            live.store(mine, std::memory_order_release);
            return mine;
        }
    };
    std::shared_ptr<Held> held_;

public:
    SharedBytes() = default;
    explicit SharedBytes(std::vector<uint8_t> &&bytes) {
        if (bytes.empty()) return;
        auto owner = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
        held_ = std::make_shared<Held>();
        held_->live.store(owner->data());
        held_->size = owner->size();
        held_->owner = std::move(owner);
    }
    // Takes over `data`, which stays valid until `release` runs.
    template <class Release>
    static SharedBytes adopt(const uint8_t *data, size_t size, Release release) {
        SharedBytes b;
        std::shared_ptr<const void> owner(data, [release](const void *) { release(); });
        if (!size) return b;
        b.held_ = std::make_shared<Held>();
        b.held_->owner = std::move(owner);
        b.held_->live.store(data);
        b.held_->size = size;
        return b;
    }

    const uint8_t *data() const { return held_ ? held_->get() : nullptr; }
    size_t size() const { return held_ ? held_->size : 0; }
    bool empty() const { return !held_; }
    void clear() { held_.reset(); }
    void swap(SharedBytes &other) { held_.swap(other.held_); }

    // Which bytes these are, without reading them back.
    const void *id() const { return held_.get(); }
    long holders() const { return held_.use_count(); }
    bool inMemory() const { return held_ && held_->live.load(std::memory_order_acquire); }
    // Moves the bytes to the card. Only while no other thread can call data()
    // and no pointer from data() is in use. Bytes freed; 0 if the card refused.
    size_t spill() {
        if (!inMemory()) return 0;
        if (!held_->file && !(held_->file = picture_spill::save(held_->live.load(), held_->size))) return 0;
        held_->live.store(nullptr);
        held_->owner.reset();
        delete[] held_->back.exchange(nullptr);
        return held_->size;
    }
};
