#ifndef HOR_DEVICE_H
#define HOR_DEVICE_H

#include <chrono>

#include "dispatcher.h"
#include "gateway.h"
#include "memory.h"
#include "messenger.h"
#include "requester.h"

namespace chrono = std::chrono;

enum class command_opcode : u8 {
    NONE = 0,
    PRINT_STATUS,
    PRINT_CHANNELS,
    PRINT_DEPOTS,
    RELOAD_CONFIG,
    RESTORE_DEPOTS,
    PRINT_HELP,
    HALT,
    MAX_OPCODES
};

struct command {
    command_opcode opcode;
    u32 data;
};

enum class depot_flag : u8 {
    NONE          = 0U,
    ACTIVE        = 1U << 0,
    NEEDS_BACKUP  = 1U << 1,
    BACKING_UP    = 1U << 2
};

enum class device_status : u8 {
    SUCCESS = 0,
    INIT_FAILED,
    READ_ERROR,
    WRITE_ERROR,
    NETWORK_ERROR,
    OUT_OF_MEMORY,
    AUTH_FAILED,
    MISSING_TOKEN,
    MISSING_PASS,
    MISSING_GUILD
};

// make device/messenger configurable/restartable (+console)
// change sizes of eg token[128], channel_name[101]

class device {
public:
    [[nodiscard]] device_status initialize(void) noexcept;
    void tick(void) noexcept;
    void terminate(void) noexcept;
private:
    static constexpr u32 CACHE_LINE_SIZE = 64U;
    static constexpr u32 DEVICE_ALLOCATOR_CAPACITY = 131072U;
    static constexpr u32 CONSOLE_QUEUE_CAPACITY = 16U;
    static constexpr u32 CHANNEL_NAME_CAPCITY = 101U;
    static constexpr u32 CHANNEL_RESPONSE_CAPACITY = 65536U;
    static constexpr u32 DEPOT_PATH_CAPACITY = 128U;
    static constexpr u32 TOKEN_SIZE = 128U;

    struct channels_table {
        u64 ids[DISCORD_MAX_CHANNELS];
        u64 parent_ids[DISCORD_MAX_CHANNELS];
        u32 counter;
        char names[DISCORD_MAX_CHANNELS][CHANNEL_NAME_CAPCITY];
    };

    struct depots_table {
        i32 commit_ids[PERFORCE_MAX_DEPOTS];
        i32 changelog_ids[PERFORCE_MAX_DEPOTS];
        i32 backup_ids[PERFORCE_MAX_DEPOTS];
        u32 counter;
        u8 flags[PERFORCE_MAX_DEPOTS];
        char paths[PERFORCE_MAX_DEPOTS][DEPOT_PATH_CAPACITY];
        char channels[PERFORCE_MAX_DEPOTS][CHANNEL_NAME_CAPCITY];
    };

    struct {
        std::thread worker;
        lf_spsc_queue<command, CONSOLE_QUEUE_CAPACITY> commands;
        std::mutex lock;
    } console;

    static_assert(std::is_trivially_copyable_v<channels_table>, 
        "channel_table must be trivially copyable.");
    static_assert(std::is_trivially_copyable_v<depots_table>, 
        "depots_table must be trivially copyable.");
    static_assert(((CHANNEL_RESPONSE_CAPACITY + sizeof(channels_table) + 128U) <= DEVICE_ALLOCATOR_CAPACITY), 
        "Device allocator capacity is too small for channel sync.");

    alignas(CACHE_LINE_SIZE) chrono::steady_clock::time_point last_gateway_ping{};
    chrono::steady_clock::time_point last_channels_sync{};
    chrono::steady_clock::time_point last_p4_login{};
    chrono::steady_clock::time_point last_p4_commits_check{};
    chrono::steady_clock::time_point last_depots_restore{};

    u8 is_gw_online{0U};
    u8 is_mess_online{0U};
    u8 is_p4_authed{0U};

    alignas(CACHE_LINE_SIZE) std::atomic<u8> is_running{0U};
    alignas(CACHE_LINE_SIZE) std::mutex lock;

    dispatcher dispatcher;
    gateway gateway;
    messenger messenger;
    requester requester;

    channels_table channels{};
    depots_table depots{};

    linear_allocator<DEVICE_ALLOCATOR_CAPACITY> allocator;

    char token[TOKEN_SIZE]{};

    typedef void (device::*cmd_handler) (const command&) noexcept;
    static const cmd_handler cmd_dispatch_table[static_cast<u8>(command_opcode::MAX_OPCODES)];

    void _console_print(const char *message) noexcept;

    void _exec_print_status(const command &command) noexcept;
    void _exec_print_channels(const command &command) noexcept;
    void _exec_print_depots(const command &command) noexcept;
    void _exec_reload_config(const command &command) noexcept;
    void _exec_restore_depots(const command &command) noexcept;
    void _exec_help(const command &command) noexcept;
    void _exec_exit(const command &command) noexcept;

    void _process_console_cmds(void) noexcept;
    void _console_tick(void) noexcept;

    [[nodiscard]] device_status _load_state(void) noexcept;
    [[nodiscard]] device_status _save_state(void) noexcept;

    [[nodiscard]] device_status _restore_gateway_connection(void) noexcept;
    [[nodiscard]] device_status _restart_messenger(void) noexcept;
    
    [[nodiscard]] device_status _load_channels(void) noexcept;
    [[nodiscard]] u64 _get_channel_id(const char *name) noexcept;

    [[nodiscard]] device_status _create_p4_ticket(void) noexcept;
    [[nodiscard]] u32 _get_p4_depot_size(const char *depot) noexcept;
    [[nodiscard]] device_status _check_p4_commits(const u32 depot_id) noexcept;
    [[nodiscard]] device_status _restore_p4_depots(void) noexcept;
    [[nodiscard]] device_status _backup_p4_depots(void) noexcept;
};

#endif // !HOR_DEVICE_H