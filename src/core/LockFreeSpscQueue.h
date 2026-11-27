#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace daw::core {

// Lock-free Single-Producer Single-Consumer (SPSC) queue for fixed-size trivially copyable events
// (such as sample-accurate MIDI events crossing from MIDI/CrossLink threads into the RT audio thread).
template <typename T>
class LockFreeSpscQueue {
    static_assert(std::is_trivially_copyable_v<T>, "LockFreeSpscQueue requires trivially copyable T");

public:
    explicit LockFreeSpscQueue(uint32_t minCapacity = 1024) {
        prepare(minCapacity);
    }

    void prepare(uint32_t minCapacity) {
        const uint32_t cap = std::bit_ceil(std::max<uint32_t>(16u, minCapacity));
        capacity_ = cap;
        mask_ = cap - 1u;
        buffer_.resize(cap);
        reset();
    }

    void reset() noexcept {
        writePos_.store(0, std::memory_order_relaxed);
        readPos_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
    }

    bool push(const T& item) noexcept {
        if (capacity_ == 0) return false;
        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        if (w - r >= capacity_) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        buffer_[static_cast<size_t>(w & mask_)] = item;
        writePos_.store(w + 1, std::memory_order_release);
        return true;
    }

    bool pop(T& out) noexcept {
        if (capacity_ == 0) return false;
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        if (r >= w) return false;
        out = buffer_[static_cast<size_t>(r & mask_)];
        readPos_.store(r + 1, std::memory_order_release);
        return true;
    }

    uint32_t size() const noexcept {
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        return static_cast<uint32_t>(w >= r ? (w - r) : 0);
    }

    uint64_t droppedCount() const noexcept { return dropped_.load(std::memory_order_relaxed); }

private:
    uint32_t capacity_ = 0;
    uint32_t mask_ = 0;
    std::vector<T> buffer_;

    alignas(64) std::atomic<uint64_t> writePos_{0};
    alignas(64) std::atomic<uint64_t> readPos_{0};
    std::atomic<uint64_t> dropped_{0};
};

}  // namespace daw::core
