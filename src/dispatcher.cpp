#include <cstring>

#include "dispatcher.h"

// public

dispatcher_status dispatcher::initialize(void) noexcept {
    this->task_counter = 0U;
    this->tasks_head = 0U;
    this->tasks_tail = 0U;
    // this->is_running.store(1U, std::memory_order_release);
    this->is_running.store(1U);

    for (u8 i = 0U; i < static_cast<u8>(task_type::VOID); i++) {
        this->handlers[i] = {nullptr, nullptr};
    }

    for (u32 i = 0U; i < MAX_THREAD_WORKERS; i++) {
        this->workers[i] = std::thread(&dispatcher::_worker_update, this);
    }

    return dispatcher_status::SUCCESS;
}

dispatcher_status dispatcher::register_handler(const task_type type, handler handler, void *context) noexcept {
    if (handler == nullptr) {
        return dispatcher_status::NO_HANDLER;
    }

    const u8 index = static_cast<u8>(type);
    
    // if (index >= static_cast<u8>(task_type::VOID)) {
    //     return dispatcher_status::NO_HANDLER;
    // }

    // std::lock_guard<std::mutex> lock(this->lock);
    // this->handlers[index] = {handler, context};

    if (index >= static_cast<u8>(task_type::VOID)) {
        return dispatcher_status::NO_HANDLER;
    }

    std::lock_guard<std::mutex> lock(this->lock);
    this->handlers[index] = {handler, context};

    return dispatcher_status::SUCCESS;
}

dispatcher_status dispatcher::enqueue(const task_type type, const void *data, u32 data_size) noexcept {
    // if (static_cast<u8>(type) >= static_cast<u8>(task_type::VOID)) {
    //     return dispatcher_status::NO_HANDLER;
    // }
    // if (data == nullptr || data_size == 0U) {
    //     return dispatcher_status::DATA_EMPTY;
    // }

    if (data == nullptr) {
        return dispatcher_status::DATA_EMPTY;
    }

    if (data_size > MAX_TASK_DATA_SIZE) {
        return dispatcher_status::DATA_TOO_LARGE;
    }

    {
        std::unique_lock<std::mutex> lock(this->lock);

        // if (this->is_running.load(std::memory_order_acquire) == 0U) {
        //     return dispatcher_status::SHUTDOWN;
        // }
        if (this->task_counter >= MAX_QUEUE_TASKS) {
            return dispatcher_status::QUEUE_FULL;
        }

        this->tasks[this->tasks_tail].type = type;
        std::memcpy(this->tasks[this->tasks_tail].data, data, data_size);

        this->task_counter++;
        // this->tasks_tail = (this->tasks_tail + 1U) & (MAX_QUEUE_TASKS - 1U);
        this->tasks_tail = (this->tasks_tail + 1) % MAX_QUEUE_TASKS;
    }

    this->cv.notify_one();

    return dispatcher_status::SUCCESS;
}

void dispatcher::terminate(void) noexcept {
    // {
    //     std::lock_guard<std::mutex> lock(this->lock);
    //     this->is_running.store(0U, std::memory_order_release);
    // }
    this->is_running.store(0U);

    this->cv.notify_all();

    for (u32 i = 0U; i < MAX_THREAD_WORKERS; i++) {
        if (this->workers[i].joinable()) {
            this->workers[i].join();
        }
    }
}

// private

void dispatcher::_worker_update(void) noexcept {
    while (true) {
        // task task{};
        // handler_entry handler{nullptr, nullptr};
        task task;

        {
            std::unique_lock<std::mutex> lock(this->lock);
            this->cv.wait(lock, [this] {
                // return this->task_counter > 0U || this->is_running.load(std::memory_order_acquire) == 0U;
                return this->task_counter > 0U || this->is_running.load() == 0U;
            });

            // if (this->task_counter == 0U || this->is_running.load(std::memory_order_acquire) == 0U) {
            if (this->task_counter == 0U || this->is_running.load() == 0U) {
                break;
            }

            task = this->tasks[this->tasks_head];
            this->task_counter--;
            // this->tasks_head = (this->tasks_head + 1U) & (MAX_QUEUE_TASKS - 1U);
            this->tasks_head = (this->tasks_head + 1) % MAX_QUEUE_TASKS;
        }

            // const u8 index = static_cast<u8>(task.type);
            // if (index < static_cast<u8>(task_type::VOID)) {
            //     handler = this->handlers[index];
            // }
        // }

        u8 index = static_cast<u8>(task.type);
        if (index < static_cast<u8>(task_type::VOID)) {
            handler_entry handler = this->handlers[index];
            if (handler.func != nullptr) {
                handler.func(task.data, handler.context);
            }
        }

        // if (handler.func != nullptr) {
        //     handler.func(task.data, handler.context);
        // }
    }
}