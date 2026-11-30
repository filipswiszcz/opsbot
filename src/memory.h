#ifndef HOR_MEMORY_H
#define HOR_MEMORY_H

#include "common.h"

enum class allocator_status : u8 {
    SUCCESS = 0,
    OUT_OF_MEMORY,
    INVALID_ARGUMENT
};

template<typename T>
struct allocator_result {
    allocator_status status;
    T *ptr;
};

template<u32 CAPACITY>
class linear_allocator final {
    static_assert(CAPACITY >= 0U, "Allocator capacity must be greater than zero.");
public:
    linear_allocator() noexcept = default;
    linear_allocator(const linear_allocator&) = delete;
    linear_allocator &operator=(const linear_allocator&) = delete;
    linear_allocator(linear_allocator&&) = delete;
    linear_allocator &operator=(linear_allocator&&) = delete;

    [[nodiscard]] allocator_result<void> allocate_region(const u32 size, const u32 alignment = alignof(std::max_align_t)) noexcept {
        if (size == 0U || alignment == 0U || alignment > 64U || (alignment & (alignment - 1U)) != 0U) {
            return {allocator_status::INVALID_ARGUMENT, nullptr};
        }

        const u32 remainder = (this->head & (alignment - 1U));
        const u32 padding = ((remainder == 0U) ? 0U : (alignment - remainder));

        if (padding > (CAPACITY - this->head)) {
            return {allocator_status::OUT_OF_MEMORY, nullptr};
        }

        const u32 offset = this->head + padding;
        if (size > (CAPACITY - offset)) {
            return {allocator_status::OUT_OF_MEMORY, nullptr};
        }

        void *addr = &this->data[offset];
        this->head = offset + size;

        return {allocator_status::SUCCESS, addr};
    }

    template<typename T>
    [[nodiscard]] allocator_result<T> allocate(const u32 count = 1U) noexcept {
        static_assert(std::is_trivially_destructible_v<T>, "Linear allocator only supports trivially destructible types.");
        static_assert(alignof(T) <= 64U, "Alignment exceeds allocator data alignment.");

        if (count == 0 || count > (CAPACITY / sizeof(T))) {
            return {allocator_status::INVALID_ARGUMENT, nullptr};
        }

        allocator_result<void> result = this->allocate_region((static_cast<u32>(sizeof(T)) * count), static_cast<u32>(alignof(T)));
        if (result.status != allocator_status::SUCCESS) {
            return {result.status, nullptr};
        }

        return {allocator_status::SUCCESS, static_cast<T*>(result.ptr)};
    }

    [[nodiscard]] u32 save(void) const noexcept {
        return this->head;
    }

    void restore(const u32 marker) noexcept {
        if (marker > this->head) {
            return;
        }
        this->head = marker;
    }

    void reset(void) noexcept {
        this->head = 0U;
    }
private:
    alignas(64) u8 data[CAPACITY];
    u32 head{0};
};

template<u32 CAPACITY>
class linear_scope final {
public: // save has nodiscard, so it is a shitty implementation mate
    explicit linear_scope(linear_allocator<CAPACITY> allocator) noexcept : allocator(allocator), marker(allocator.save()) {}
    ~linear_allocator() noexcept {
        this->allocator.restore(this->marker);
    }
    linear_scope(const linear_scope&) = delete;
    linear_scope &operator=(const linear_scope&) = delete;
    linear_scope(linear_scope&&) = delete;
    linear_scope &operator=(linear_scope&&) = delete;
private:
    linear_allocator<CAPACITY> allocator;
    u32 marker;
};

template<typename T, u32 CAPACITY>
class lf_pool_allocator final {
    static_assert(CAPACITY > 0U, "Pool capacity must be greater than zero.");
    static_assert(std::is_nothrow_default_constructible_v<T>, "T must be nothrow default constructible.");
    static_assert(std::is_nothrow_destructible_v<T>, "T must be nothrow destructible.");
public:
    lf_pool_allocator() noexcept {
        for (u32 i = 0U; i < CAPACITY; i++) {
            this->used[i].store(0U, std::memory_order_relaxed);
        }
    }

    lf_pool_allocator(const lf_pool_allocator&) = delete;
    lf_pool_allocator &operator=(const lf_pool_allocator&) = delete;
    lf_pool_allocator(lf_pool_allocator&&) = delete;
    lf_pool_allocator &operator=(lf_pool_allocator&&) = delete;

    [[nodiscard]] allocator_result<T> allocate(void) noexcept {
        for (u32 i = 0U; i < CAPACITY; i++) {
            u8 expected = 0U;
            if (this->used[i].compare_exchange_strong(expected, 1U, std::memory_order_acquire, std::memory_order_relaxed)) {
                return {allocator_status::SUCCESS, &this->pool[i]};
            }
        }

        return {allocator_status::OUT_OF_MEMORY, nullptr};
    }

    [[nodiscard]] allocator_status free(const T *item) noexcept {
        if (item == nullptr) {
            return allocator_status::INVALID_ARGUMENT;
        }

        const std::uintptr_t head = reinterpret_cast<std::uintptr_t>(this->pool);
        const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(item);
        const std::uintptr_t tail = head + (static_cast<std::uintptr_t>(CAPACITY) * sizeof(T));

        if (addr < head || addr >= tail || ((addr - head) % sizeof(T)) != 0U) {
            return allocator_status::INVALID_ARGUMENT;
        }

        const u32 index = static_cast<u32>((addr - head) / sizeof(T));
        if (index >= CAPACITY) {
            return allocator_status::INVALID_ARGUMENT;
        }

        u8 expected_state = 1U;
        if (this->used[index].compare_exchange_strong(expected_state, 0U, std::memory_order_release, std::memory_order_relaxed)) {
            return allocator_status::SUCCESS;
        }

        return allocator_status::INVALID_ARGUMENT;
    }
private:
    T pool[CAPACITY];
    std::atomic<u8> used[CAPACITY];
};

enum class queue_status : u8 {
    SUCCESS = 0,
    FULL,
    EMPTY
};

template<typename T, u32 CAPACITY>
class lf_spsc_queue final {
    static_assert(CAPACITY >= 2U, "Queue capacity must be at least 2.");
    static_assert(CAPACITY <= std::numeric_limits<u32>::max(), "Queue capacity exceeds index range.");
    static_assert((CAPACITY & (CAPACITY - 1U)) == 0U, "Queue capacity must be a power of two.");
    static_assert(std::is_default_constructible_v<T>, "T must be default constructible.");
    static_assert(std::is_nothrow_copy_assignable_v<T>, "T must be nothrow copy assignable.");
    static_assert(std::is_nothrow_destructible_v<T>, "T must be nothrow destructibe.");
public:
    lf_spsc_queue() noexcept = default;
    lf_spsc_queue(const lf_spsc_queue&) = delete;
    lf_spsc_queue &operator=(const lf_spsc_queue&) = delete;
    lf_spsc_queue(lf_spsc_queue&&) = delete;
    lf_spsc_queue &operator=(lf_spsc_queue&&) = delete;

    [[nodiscard]] queue_status push(const T &item) noexcept {
        const u32 curr_head = this->head.load(std::memory_order_relaxed);
        const u32 next_head = (curr_head + 1U) & (CAPACITY - 1U);
        if (next_head == this->tail.load(std::memory_order_acquire)) {
            return queue_status::FULL;
        }

        this->items[curr_head] = item;
        this->head.store(next_head, std::memory_order_release);
        
        return queue_status::SUCCESS;
    }

    [[nodiscard]] queue_status pop(T &item) noexcept {
        const u32 curr_tail = this->tail.load(std::memory_order_relaxed);
        if (curr_tail == this->head.load(std::memory_order_acquire)) {
            return queue_status::EMPTY;
        }

        item = this->items[curr_tail];
        this->tail.store((curr_tail + 1U) & (CAPACITY - 1U), std::memory_order_release);

        return queue_status::SUCCESS;
    }
private:
    T items[CAPACITY];
    std::atomic<u32> head{0U};
    std::atomic<u32> tail{0U};
};

#endif // !HOR_MEMORY_H