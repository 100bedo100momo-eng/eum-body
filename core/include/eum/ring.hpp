// EUM Emulator - lock-free SPSC ring used for the host->QEMU input path.
// One producer (the Raw Input / WM_INPUT thread) and one consumer (the QEMU
// input kick thread) share the ring through shared memory; no locks, no
// allocation, no syscalls on the hot path.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace eum {

// Wire format written by the host input thread and read by the QEMU chardev.
// Fixed layout (16 bytes) so C and C++ agree without a codegen step.
struct InputPacket {
    std::int64_t qpc_us;   // QueryPerformanceCounter converted to microseconds
    std::uint16_t type;    // 0=touch, 1=key, 2=mode switch, 3=heartbeat
    std::uint8_t slot;     // multitouch slot 0..9
    std::uint8_t phase;    // 0=down, 1=move, 2=up
    std::uint16_t pressure;
    std::uint16_t flags;   // reserved
    float x;               // normalised 0..1
    float y;
};
static_assert(sizeof(InputPacket) == 24, "InputPacket layout is part of the host/QEMU ABI");

template <typename T, std::size_t Capacity>
class SpscRing {
    static_assert(Capacity >= 2, "ring needs at least two slots");
    static_assert((Capacity & (Capacity - 1)) == 0, "capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<T>, "ring payload must be trivially copyable");

public:
    // Producer side. Returns false when full (caller should count a drop, never
    // block: a blocked input thread is worse than a dropped sample).
    bool push(const T& value) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & kMask;
        if (next == tail_.load(std::memory_order_acquire)) {
            ++dropped_;
            return false;
        }
        buffer_[head] = value;
        head_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& out) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) return false;
        out = buffer_[tail];
        tail_.store((tail + 1) & kMask, std::memory_order_release);
        return true;
    }

    std::size_t size() const {
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        return (head + Capacity - tail) & kMask;
    }

    bool empty() const { return size() == 0; }
    static constexpr std::size_t capacity() { return Capacity - 1; }
    std::uint64_t dropped() const { return dropped_; }

    void reset() {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        dropped_ = 0;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    T buffer_[Capacity]{};
    std::uint64_t dropped_ = 0;
};

using InputRing = SpscRing<InputPacket, 4096>;

}  // namespace eum
