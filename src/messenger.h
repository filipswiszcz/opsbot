#ifndef HOR_MESSENGER_H
#define HOR_MESSENGER_H

#include "common.h"
// #include "memory.h"

class dispatcher;
class requester;

struct message {
    char url[128];
    char headers[256];
    char data[2048];
    u32 data_size;
};

enum class messenger_status : u8 {
    SUCCESS = 0,
    INIT_ERROR,
    INVALID_ARG,
    OUT_OF_MEMORY,
    MSG_NOT_SENT,
    DISPATCH_ERROR
};

class messenger {
public:
    [[nodiscard]] messenger_status initialize(dispatcher *dispatcher, requester *requester, const char *token) noexcept; // needs access to requester or tasks dispatcher
    [[nodiscard]] messenger_status send(const u64 channel_id, const char *content) noexcept; // more args
private:
    static constexpr u32 MESSAGE_POOL_CAPACITY = 16U;

    dispatcher *dispatcher{nullptr};
    requester *requester{nullptr};

    char auth_header[128]{};

    // lf_pool_allocator<message, MESSAGE_POOL_CAPACITY> pool;

    static void _worker_execute_send(const u8 *data, void *context) noexcept;
};

#endif // !HOR_MESSENGER_H