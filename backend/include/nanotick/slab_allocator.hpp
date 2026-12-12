#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace nanotick {

/**
 * @brief Fixed-capacity O(1) Slab / Memory Pool Allocator.
 *
 * Pre-allocates all object slots once at construction using a contiguous block
 * and an intrusive index free-list. After initialization, allocate() and
 * deallocate() perform zero heap allocations and execute in deterministic O(1) time.
 */
template <typename T, std::size_t Capacity>
class SlabAllocator {
    static_assert(Capacity > 0 && Capacity < std::numeric_limits<uint32_t>::max(),
                  "SlabAllocator Capacity must fit in uint32_t");

    struct alignas(alignof(T)) Slot {
        std::byte storage[sizeof(T)];
        uint32_t next_free;
    };

    static constexpr uint32_t kInvalidIdx = std::numeric_limits<uint32_t>::max();

public:
    SlabAllocator()
        : slots_(std::make_unique<Slot[]>(Capacity)) {
        reset();
    }

    SlabAllocator(const SlabAllocator&) = delete;
    SlabAllocator& operator=(const SlabAllocator&) = delete;

    ~SlabAllocator() {
        // Non-trivial types are expected to be deallocated by owner prior to pool destruction,
        // or be trivially destructible.
    }

    void reset() noexcept {
        for (std::size_t i = 0; i + 1 < Capacity; ++i) {
            slots_[i].next_free = static_cast<uint32_t>(i + 1);
        }
        slots_[Capacity - 1].next_free = kInvalidIdx;
        free_head_ = 0;
        used_ = 0;
    }

    template <typename... Args>
    [[nodiscard]] T* allocate(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        if (free_head_ == kInvalidIdx) {
            return nullptr;
        }
        const uint32_t idx = free_head_;
        free_head_ = slots_[idx].next_free;
        ++used_;
        return ::new (static_cast<void*>(slots_[idx].storage)) T(std::forward<Args>(args)...);
    }

    void deallocate(T* ptr) noexcept {
        if (ptr == nullptr) {
            return;
        }
        const auto* byte_ptr = reinterpret_cast<const std::byte*>(ptr);
        const auto* base_ptr = reinterpret_cast<const std::byte*>(slots_.get());
        const std::ptrdiff_t offset = byte_ptr - base_ptr;
        const std::size_t idx = static_cast<std::size_t>(offset) / sizeof(Slot);

        if constexpr (!std::is_trivially_destructible_v<T>) {
            ptr->~T();
        }
        slots_[idx].next_free = free_head_;
        free_head_ = static_cast<uint32_t>(idx);
        --used_;
    }

    [[nodiscard]] bool owns(const T* ptr) const noexcept {
        if (ptr == nullptr) {
            return false;
        }
        const auto* byte_ptr = reinterpret_cast<const std::byte*>(ptr);
        const auto* base_ptr = reinterpret_cast<const std::byte*>(slots_.get());
        const auto* end_ptr = base_ptr + (Capacity * sizeof(Slot));
        return byte_ptr >= base_ptr && byte_ptr < end_ptr;
    }

    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
    [[nodiscard]] std::size_t used_count() const noexcept { return used_; }
    [[nodiscard]] std::size_t available() const noexcept { return Capacity - used_; }

private:
    std::unique_ptr<Slot[]> slots_;
    uint32_t free_head_{0};
    std::size_t used_{0};
};

} // namespace nanotick
