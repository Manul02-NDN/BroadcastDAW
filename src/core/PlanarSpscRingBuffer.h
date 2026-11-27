#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace daw::core {

// Lock-free Single-Producer Single-Consumer (SPSC) planar float32 audio ring buffer.
// Designed for zero-allocation, zero-mutex bridging between the Real-Time audio thread
// and non-RT threads (CrossLink network I/O, Multitrack Disk Writer, Personal Monitor Server).
class PlanarSpscRingBuffer {
public:
    PlanarSpscRingBuffer() = default;

    // Must be called ONLY when producer & consumer are stopped (non-RT).
    void prepare(uint32_t numChannels, uint32_t minCapacityFrames) {
        channels_ = std::max<uint32_t>(1u, numChannels);
        uint32_t cap = std::max<uint32_t>(64u, minCapacityFrames);
        capacity_ = std::bit_ceil(cap);
        mask_ = capacity_ - 1u;
        data_.assign(static_cast<size_t>(channels_) * static_cast<size_t>(capacity_), 0.0f);
        reset();
    }

    // Must be called ONLY when producer & consumer are stopped (or synchronized externally).
    void reset() noexcept {
        writePos_.store(0, std::memory_order_relaxed);
        readPos_.store(0, std::memory_order_relaxed);
        overruns_.store(0, std::memory_order_relaxed);
        underruns_.store(0, std::memory_order_relaxed);
    }

    uint32_t channels() const noexcept { return channels_; }
    uint32_t capacity() const noexcept { return capacity_; }

    uint32_t availableToRead() const noexcept {
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        return static_cast<uint32_t>(w >= r ? (w - r) : 0);
    }

    uint32_t availableToWrite() const noexcept {
        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const uint64_t used = (w >= r) ? (w - r) : 0;
        return used < capacity_ ? static_cast<uint32_t>(capacity_ - used) : 0u;
    }

    // Producer side (RT-safe: pure atomics + memcpy).
    // Returns the number of frames actually written (< numFrames indicates overrun).
    uint32_t writePlanar(const float* const* srcPlanes, uint32_t numChannels, uint32_t numFrames) noexcept {
        if (capacity_ == 0 || numFrames == 0) return 0;

        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const uint64_t used = (w >= r) ? (w - r) : 0;
        const uint32_t freeFrames = used < capacity_ ? static_cast<uint32_t>(capacity_ - used) : 0u;
        const uint32_t toWrite = std::min(numFrames, freeFrames);

        if (toWrite < numFrames) {
            overruns_.fetch_add(1, std::memory_order_relaxed);
        }
        if (toWrite == 0) return 0;

        const uint32_t startIdx = static_cast<uint32_t>(w & mask_);
        const uint32_t firstPart = std::min(toWrite, capacity_ - startIdx);
        const uint32_t secondPart = toWrite - firstPart;
        const uint32_t copyCh = std::min(channels_, numChannels);

        for (uint32_t ch = 0; ch < copyCh; ++ch) {
            float* dstBase = data_.data() + static_cast<size_t>(ch) * capacity_;
            const float* src = srcPlanes ? srcPlanes[ch] : nullptr;
            if (src != nullptr) {
                std::memcpy(dstBase + startIdx, src, firstPart * sizeof(float));
                if (secondPart > 0) {
                    std::memcpy(dstBase, src + firstPart, secondPart * sizeof(float));
                }
            } else {
                std::memset(dstBase + startIdx, 0, firstPart * sizeof(float));
                if (secondPart > 0) {
                    std::memset(dstBase, 0, secondPart * sizeof(float));
                }
            }
        }
        for (uint32_t ch = copyCh; ch < channels_; ++ch) {
            float* dstBase = data_.data() + static_cast<size_t>(ch) * capacity_;
            std::memset(dstBase + startIdx, 0, firstPart * sizeof(float));
            if (secondPart > 0) {
                std::memset(dstBase, 0, secondPart * sizeof(float));
            }
        }

        writePos_.store(w + toWrite, std::memory_order_release);
        return toWrite;
    }

    // Consumer side (RT-safe: pure atomics + memcpy).
    // Always writes `numFrames` into `dstPlanes` (zero-filling any missing tail on underrun).
    // Returns the number of real frames read from the ring (< numFrames indicates underrun).
    uint32_t readPlanar(float* const* dstPlanes, uint32_t numChannels, uint32_t numFrames) noexcept {
        if (capacity_ == 0 || numFrames == 0 || dstPlanes == nullptr) return 0;

        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint32_t avail = static_cast<uint32_t>(w >= r ? (w - r) : 0);
        const uint32_t toRead = std::min(numFrames, avail);

        if (toRead < numFrames) {
            underruns_.fetch_add(1, std::memory_order_relaxed);
        }

        const uint32_t copyCh = std::min(channels_, numChannels);
        if (toRead > 0) {
            const uint32_t startIdx = static_cast<uint32_t>(r & mask_);
            const uint32_t firstPart = std::min(toRead, capacity_ - startIdx);
            const uint32_t secondPart = toRead - firstPart;

            for (uint32_t ch = 0; ch < copyCh; ++ch) {
                float* dst = dstPlanes[ch];
                if (!dst) continue;
                const float* srcBase = data_.data() + static_cast<size_t>(ch) * capacity_;
                std::memcpy(dst, srcBase + startIdx, firstPart * sizeof(float));
                if (secondPart > 0) {
                    std::memcpy(dst + firstPart, srcBase, secondPart * sizeof(float));
                }
                if (toRead < numFrames) {
                    std::memset(dst + toRead, 0, (numFrames - toRead) * sizeof(float));
                }
            }
            readPos_.store(r + toRead, std::memory_order_release);
        } else {
            for (uint32_t ch = 0; ch < copyCh; ++ch) {
                if (dstPlanes[ch]) {
                    std::memset(dstPlanes[ch], 0, numFrames * sizeof(float));
                }
            }
        }

        for (uint32_t ch = copyCh; ch < numChannels; ++ch) {
            if (dstPlanes[ch]) {
                std::memset(dstPlanes[ch], 0, numFrames * sizeof(float));
            }
        }

        return toRead;
    }

    // Consumer-only helper: trims excess buffered frames to cap latency after hiccups.
    uint32_t trimToMaxFill(uint32_t maxKeepFrames) noexcept {
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint64_t avail = (w >= r) ? (w - r) : 0;
        if (avail <= maxKeepFrames) return 0;
        const uint64_t drop = avail - maxKeepFrames;
        readPos_.store(r + drop, std::memory_order_release);
        return static_cast<uint32_t>(drop);
    }

    uint64_t overruns() const noexcept { return overruns_.load(std::memory_order_relaxed); }
    uint64_t underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }

private:
    uint32_t channels_ = 0;
    uint32_t capacity_ = 0;
    uint32_t mask_ = 0;
    std::vector<float> data_;

    alignas(64) std::atomic<uint64_t> writePos_{0};
    alignas(64) std::atomic<uint64_t> readPos_{0};
    alignas(64) std::atomic<uint64_t> overruns_{0};
    std::atomic<uint64_t> underruns_{0};
};

}  // namespace daw::core
