#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
    #include <conio.h>
#else
    #include <poll.h>
    #include <unistd.h>
#endif

#include "device.h"

#define GATEWAY_PING_INTERVAL 1 // seconds
#define GATEWAY_RECONNECT_INTERVAL 10 // seconds
#define CHANNEL_SYNC_INTERVAL 4 // hours
#define PERFORCE_KEEP_ALIVE_INTERVAL 360 // minutes
#define PERFORCE_LOGIN_INTERVAL 2 // minutes
#define PERFORCE_CHECK_COMMITS_INTERVAL 2 // minutes
#define PERFORCE_RESTORE_DEPOTS_INTERVAL 8 // minutes

constexpr const char *DEVICE_STATE_FILE = "device.dat";

device_status device::initialize(void) noexcept {
    const char *token = std::getenv("TOKEN");
    if (token == nullptr || std::strlen(token) == 0) {
        this->_console_print("ERR: Missing token.");
        return device_status::INIT_FAILED;
    }

    std::strncpy(this->token, token, sizeof(this->token) - 1);
    this->token[sizeof(this->token) - 1] = '\0';

    this->is_running.store(1U, std::memory_order_relaxed);
    this->is_gw_online = 0U;
    this->is_mess_online = 0U;
    this->is_p4_authed = 0U;

    requester_status req_init_status = this->requester.initialize();
    if (req_init_status != requester_status::SUCCESS) {
        this->_console_print("ERR: Requester not initialized.");
        return device_status::INIT_FAILED;
    }

    dispatcher_status disp_init_status = this->dispatcher.initialize();
    if (disp_init_status != dispatcher_status::SUCCESS) {
        this->_console_print("ERR: Dispatcher not initialized.");
        return device_status::INIT_FAILED;
    }

    gateway_status gate_init_status = this->gateway.initialize(token);
    if (gate_init_status == gateway_status::SUCCESS) {
        this->is_gw_online = 1;
        this->_console_print("INFO: Gateway online.");
    } else {
        this->_console_print("WARN: Gateway offline.");
    }

    this->last_gateway_ping = chrono::steady_clock::now(); 

    // archiver init
    if (1) {
        this->_console_print("WARN: Archiver offline.");
    }

    messenger_status mess_init_status = this->messenger.initialize(&this->dispatcher, &this->requester, token);
    if (mess_init_status == messenger_status::SUCCESS) {
        this->is_mess_online = 1;
        this->_console_print("INFO: Messenger online.");
    } else {
        this->_console_print("WARN: Messenger offline.");
    }

    device_status dev_load_status = this->_load_state();
    if (dev_load_status != device_status::SUCCESS) {
        this->_console_print("WARN: Could not access or create state file. Defaulting commit ID to 0.");
    }

    device_status dev_chann_status = this->_load_channels();
    if (dev_chann_status != device_status::SUCCESS) {
        this->_console_print("WARN: Channels sync failed.");
    }

    this->last_channels_sync = chrono::steady_clock::now();

    // device_status dev_p4_login = this->_create_p4_ticket();
    // if (dev_p4_login == device_status::SUCCESS) {
    //     this->is_p4_authed = 1;
    //     this->_console_print("INFO: P4 authorized.");
    // } else {
    //     this->_console_print("WARN: P4 auth failed.");
    // }

    // this->last_p4_login = chrono::steady_clock::now();

    (void) this->_restore_p4_depots(); // decide from where should info be printed

    this->last_p4_commits_check = chrono::steady_clock::now();
    this->last_depots_restore = chrono::steady_clock::now();

    this->console.worker = std::thread(&device::_console_tick, this);

    return device_status::SUCCESS;
}

void device::tick(void) noexcept {
    while (this->is_running.load(std::memory_order_acquire) != 0U) {
        auto clock_now = chrono::steady_clock::now();

        auto gw_ping_elapsed = chrono::duration_cast<chrono::seconds>(clock_now - this->last_gateway_ping).count();
        if (this->is_gw_online) {
            if (gw_ping_elapsed >= GATEWAY_PING_INTERVAL) {
                gateway_status gw_ping_status = this->gateway.ping();
                if (gw_ping_status != gateway_status::SUCCESS) {
                    this->is_gw_online = 0;
                    this->_console_print("WARN: Gateway connection dropped.");
                }
                this->last_gateway_ping = clock_now;
            }
        } else if (gw_ping_elapsed >= GATEWAY_RECONNECT_INTERVAL) {
            this->_restore_gateway_connection();
            this->last_gateway_ping = clock_now;
        }

        auto chann_sync_elapsed = chrono::duration_cast<chrono::hours>(clock_now - this->last_channels_sync).count();
        if (chann_sync_elapsed >= CHANNEL_SYNC_INTERVAL) {
            device_status chann_sync_status = this->_load_channels();
            if (chann_sync_status != device_status::SUCCESS) {
                this->_console_print("WARN: Channels sync failed.");
            }
            this->last_channels_sync = clock_now;
        }

        auto p4_login_elapsed = chrono::duration_cast<chrono::minutes>(clock_now - this->last_p4_login).count();
        if (this->is_p4_authed) {
            if (p4_login_elapsed >= PERFORCE_KEEP_ALIVE_INTERVAL) {
                device_status dev_p4_login_status = this->_create_p4_ticket();
                if (dev_p4_login_status != device_status::SUCCESS) {
                    this->is_p4_authed = 0U;
                    this->_console_print("WARN: P4 auth failed.");
                } else {
                    this->_console_print("INFO: P4 authorized.");
                }
                this->last_p4_login = clock_now;
            }
        } else if (p4_login_elapsed >= PERFORCE_LOGIN_INTERVAL) {
            if (this->_create_p4_ticket() == device_status::SUCCESS) {
                this->is_p4_authed = 1U;
            }
            this->last_p4_login = clock_now;
        }

        auto p4_check_commits_elapsed = chrono::duration_cast<chrono::minutes>(clock_now - this->last_p4_commits_check).count();
        if (p4_check_commits_elapsed >= PERFORCE_CHECK_COMMITS_INTERVAL) {
            for (u32 i = 0; i < this->depots.counter; i++) {
                
                u8 is_active = 0U;
                {
                    std::lock_guard<std::mutex> lock(this->lock);
                    is_active = has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
                }

                // if (this->depots.is_active[i]) {
                if (is_active) {
                    device_status dev_check_commits_status = this->_check_p4_commits(i);
                    if (dev_check_commits_status != device_status::SUCCESS) {
                        // this->depots.is_active[i] = 0;
                        {
                            std::lock_guard<std::mutex> lock(this->lock);
                            unset_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
                        }
                        char message[256];
                        std::snprintf(message, sizeof(message), "WARN: Depot %s is unreachable or invalid. Disabling..", this->depots.paths[i]);
                        this->_console_print(message);
                    }
                }
            }
            this->last_p4_commits_check = clock_now;
        }

        auto p4_restore_depots_elapsed = chrono::duration_cast<chrono::minutes>(clock_now - this->last_depots_restore).count();
        if (p4_restore_depots_elapsed >= PERFORCE_RESTORE_DEPOTS_INTERVAL) {
            switch (device_status dev_restore_depots_status = this->_restore_p4_depots()) {
                case device_status::SUCCESS:
                    break;
                case device_status::AUTH_FAILED:
                    this->_console_print("WARN: Perforce auth failed.");
                    break;
            }
            this->last_depots_restore = clock_now;
        }

        // handle responses from the server (eg /status)
        this->_process_console_cmds();
        if (this->is_running.load(std::memory_order_acquire) == 0U) {
            break;
        }

        this->allocator.reset();

        std::this_thread::sleep_for(chrono::milliseconds(200));
    }
}

void device::terminate(void) noexcept {
    this->is_running.store(0U, std::memory_order_release);
    if (this->console.worker.joinable()) {
        this->console.worker.join();
    }
    this->gateway.terminate();
    this->dispatcher.terminate();
    this->requester.terminate();
}

const device::cmd_handler device::cmd_dispatch_table[static_cast<u8>(command_opcode::MAX_OPCODES)] {
    nullptr,
    &device::_exec_print_status,
    &device::_exec_print_channels,
    &device::_exec_print_depots,
    &device::_exec_reload_config,
    &device::_exec_restore_depots,
    &device::_exec_help,
    &device::_exec_exit
};

void device::_console_print(const char *message) noexcept {
    if (message == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\r\033[2K" << message << "\ndevice >> " << std::flush;
}

void device::_exec_print_status(const command &command) noexcept {
    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\n\r\033[2KSystem:\n" 
        << " Gateway:   " << (this->is_gw_online ? "online" : "offline") << "\n"
        << " Archiver:  " << "offline" << "\n"
        << " Messenger: " << (this->is_mess_online ? "online" : "offline") << "\n\ndevice >> " << std::flush;
}

void device::_exec_print_channels(const command &command) noexcept {
    (void) command;
    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\n\r\033[2KMapped channels:\n";
    for (u32 i = 0U; i < this->channels.counter; i++) {
        if (this->channels.parent_ids[i] != 0U) {
            continue;
        }
        std::cout << " " << this->channels.names[i] << "/\n";
        for (u32 j = 0U; j < this->channels.counter; j++) {
            if (this->channels.parent_ids[j] != this->channels.ids[i]) {
                continue;
            }
            std::cout << " |-- " << this->channels.names[j] << "\n";
        }
    }
    std::cout << "\ndevice >> " << std::flush;
}

void device::_exec_print_depots(const command &command) noexcept {
    (void) command;
    
    u32 active_depots = 0;
    for (u32 i = 0U; i < this->depots.counter; i++) {
        u8 is_active = 0U;
        {
            std::lock_guard<std::mutex> lock(this->lock);
            is_active = has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
        }
        if (is_active) {
            active_depots++;
        }
    }

    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\n\r\033[2KDepots (" << this->depots.counter << ", " << active_depots << " active)" << ":\n";
    for (u32 i = 0U; i < this->depots.counter; i++) {
        u64 size = this->_get_p4_depot_size(this->depots.paths[i]);
        
        char content[64];
        if (size >= GiB) {
            (void) std::snprintf(content, sizeof(content), "%.2f GiB", (static_cast<f64>(size) / GiB));
        } else if (size >= MiB) {
            (void) std::snprintf(content, sizeof(content), "%.2f MiB", (static_cast<f64>(size) / MiB));
        } else if (size >= KiB) {
            (void) std::snprintf(content, sizeof(content), "%.2f KiB", (static_cast<f64>(size) / KiB));
        } else {
            (void) std::snprintf(content, sizeof(content), "%llu bytes", size);
        }

        u8 is_active = 0U;
        {
            std::lock_guard<std::mutex> lock(this->lock);
            is_active = has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
        }

        std::cout << " depot=" << this->depots.paths[i]
            << ", channel=" << this->depots.channels[i]
            << ", commit_id=" << this->depots.commit_ids[i]
            << ", changelog_id=" << this->depots.changelog_ids[i]
            << ", active=" << (is_active ? "yes" : "no")
            << ", size=" << content << "\n";
    }

    std::cout << "\ndevice >> " << std::flush;
}

void device::_exec_reload_config(const command &command) noexcept {
    (void) command;

    if (this->_load_state() != device_status::SUCCESS) {
        this->_console_print("WARN: Config reload failed. Keeping previous depot state.");
        return;
    }

    char message[128];
    std::snprintf(message, sizeof(message), "INFO: Config reloaded (%u depots).", this->depots.counter);
    this->_console_print(message);

    if (this->_load_channels() != device_status::SUCCESS) {
        this->_console_print("WARN: Channel sync failed during reload.");
    } else {
        this->last_channels_sync = chrono::steady_clock::now();
    }
}

void device::_exec_restore_depots(const command &command) noexcept {
    (void) command;
    switch (device_status dev_restore_depots_status = this->_restore_p4_depots()) {
        case device_status::SUCCESS:
            break;
        case device_status::AUTH_FAILED:
            this->_console_print("WARN: Perforce auth failed.");
            break;
    }
    this->last_depots_restore = chrono::steady_clock::now();
}

void device::_exec_help(const command &command) noexcept {
    (void) command;
    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\n\r\033[2KCommands:\n" 
        << " system: lists modules and their state\n"
        << " channels: lists Discord server's channels\n"
        << " depots: lists Perforce depots\n"
        << " exit: halts the program" << "\n\ndevice >> " << std::flush;
}

void device::_exec_exit(const command &command) noexcept {
    (void) command;
    std::lock_guard<std::mutex> lock(this->console.lock);
    std::cout << "\r\033[2KHalting..\n" << std::flush;
    this->is_running.store(0U, std::memory_order_release);
}

void device::_process_console_cmds(void) noexcept {
    command command;
    while (this->console.commands.pop(command) != queue_status::EMPTY) {
        const u8 opcode = static_cast<u8>(command.opcode);
        if (opcode > 0 && opcode < static_cast<u8>(command_opcode::MAX_OPCODES)) {
            if (this->cmd_dispatch_table[opcode] == nullptr) {
                continue;
            }
            (this->*cmd_dispatch_table[opcode])(command);
        }
    }
}

void device::_console_tick(void) noexcept {
    char input[256];
    while (this->is_running.load(std::memory_order_acquire) != 0U) {
        u8 has_input = 0U;

#ifdef _WIN32
        if (_kbhit()) {
            has_input = 1U;
        }
#else
        struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
        if (poll(&pfd, 1, 100) > 0 && (pfd.revents & POLLIN)) {
            has_input = 1U;
        }
#endif

        if (has_input) {
            if (std::fgets(input, sizeof(input), stdin) != nullptr) {
                size_t input_len = std::strlen(input);
                while (input_len > 0 && (input[input_len - 1] == '\n' || input[input_len - 1] == '\r')) {
                    input[input_len - 1] = '\0';
                    input_len--;
                }

                if (input_len > 0) {
                    command command;
                    command.opcode = command_opcode::NONE;
                    command.data = 0;

                    if (std::strcmp(input, "system") == 0) {
                        command.opcode = command_opcode::PRINT_STATUS;
                    } else if (std::strcmp(input, "channels") == 0) {
                        command.opcode = command_opcode::PRINT_CHANNELS;
                    } else if (std::strcmp(input, "depots") == 0) {
                        command.opcode = command_opcode::PRINT_DEPOTS;
                    } else if (std::strcmp(input, "reload") == 0) {
                        command.opcode = command_opcode::RELOAD_CONFIG;
                    } else if (std::strcmp(input, "restore") == 0) {
                        command.opcode = command_opcode::RESTORE_DEPOTS;
                    } else if (std::strcmp(input, "help") == 0) {
                        command.opcode = command_opcode::PRINT_HELP;
                    } else if (std::strcmp(input, "exit") == 0) {
                        command.opcode = command_opcode::HALT;
                    }

                    if (command.opcode != command_opcode::NONE) {
                        this->console.commands.push(command);
                    } else {
                        this->_console_print("INFO: Unknown command.");
                    }
                } else {
                    std::lock_guard<std::mutex> lock(this->console.lock);
                    std::cout << "device >> " << std::flush;
                }
            }
        }

#ifdef _WIN32
        std::this_thread::sleep_for(chrono::milliseconds(100));
#endif
    }
}

device_status device::_load_state() noexcept {
    FILE *file = std::fopen(DEVICE_STATE_FILE, "r");
    if (file == nullptr) {
        if (errno == ENOENT) {
            this->depots.counter = 0U;
            return this->_save_state();
        }
        return device_status::READ_ERROR;
    }

    decltype(this->depots) depots_copy{};
    u32 malformed_lines = 0U;

    char line[320];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        char *cursor = line;
        while (*cursor == ' ' || *cursor == '\t') {
            cursor++;
        }

        if (*cursor == '\0' || *cursor == '\n' || *cursor == '\r' || *cursor == '#') {
            continue;
        }
        if (depots_copy.counter >= PERFORCE_MAX_DEPOTS) {
            this->_console_print("WARN: PERFORCE_MAX_DEPOTS limit reached; remaining entries ignored.");
            break;
        }

        char path[128] = {0};
        char channel[101] = {0};
        i32 commit_id = 0, changelog_id = 0, backup_id = 0;

        const i32 line = std::sscanf(cursor, "depot=%127[^,],%100[^,],%d,%d,%d", path, channel, &commit_id, &changelog_id, &backup_id);
        if (line >= 3) {
            const u32 id = depots_copy.counter;
            std::strncpy(depots_copy.paths[id], path, sizeof(depots_copy.paths[0]) - 1U);
            depots_copy.paths[id][sizeof(depots_copy.paths[0]) - 1U] = '\0';
            std::strncpy(depots_copy.channels[id], channel, sizeof(depots_copy.channels[0]) - 1U);
            depots_copy.channels[id][sizeof(depots_copy.channels[0]) - 1U] = '\0';
            depots_copy.commit_ids[id] = commit_id;
            depots_copy.changelog_ids[id] = (line >= 4) ? changelog_id : 0;  
            depots_copy.backup_ids[id] = (line == 5) ? backup_id : 0;
            depots_copy.flags[id] = static_cast<u8>(depot_flag::NONE);
            // if (this->is_p4_authed) {
            //     set_flag(depots_copy.flags[id], static_cast<u8>(depot_flag::ACTIVE));
            // }
            depots_copy.counter++;
        } else {
            malformed_lines++;
        }
    }

    (void) std::fclose(file);

    if (malformed_lines > 0U) {
        char warn[128];
        std::snprintf(warn, sizeof(warn), "WARN: Skipped %u malformed line(s) in %s.", malformed_lines, DEVICE_STATE_FILE);
        this->_console_print(warn);

        if (depots_copy.counter == 0U) {
            return device_status::READ_ERROR;
        }
    }

    {
        std::lock_guard<std::mutex> lock(this->lock);
        std::memcpy(&this->depots, &depots_copy, sizeof(this->depots));
    }

    return device_status::SUCCESS;
}

device_status device::_save_state(void) noexcept {
    FILE *file = std::fopen(DEVICE_STATE_FILE, "w");
    if (file == nullptr) {
        return device_status::WRITE_ERROR;
    }

    for (u32 i = 0; i < this->depots.counter; i++) {
        std::fprintf(file, "depot=%s,%s,%d,%d,%d\n", 
            this->depots.paths[i], 
            this->depots.channels[i], 
            this->depots.commit_ids[i],
            this->depots.changelog_ids[i],
            this->depots.backup_ids[i]
        );
    }

    (void) std::fclose(file);

    return device_status::SUCCESS;
}

device_status device::_load_channels(void) noexcept {
    const char *guild = std::getenv("GUILD");
    if (guild == nullptr || std::strlen(guild) == 0) {
        this->_console_print("ERR: Missing guild ID.");
        this->_console_print("Skipping channel sync..");
        return device_status::MISSING_GUILD;
    }

    char url[256], headers[256];
    std::snprintf(url, sizeof(url), "%s/guilds/%s/channels", DISCORD_API_URL, guild);
    std::snprintf(headers, sizeof(headers), "Authorization: Bot %s\r\nContent-Type: application/json\r\n", this->token);

    constexpr u32 RESPONSE_SIZE = 65536U;

    linear_scope scope(this->allocator);

    allocator_result<char> response_result = this->allocator.allocate<char>(RESPONSE_SIZE);
    if (response_result.status != allocator_status::SUCCESS) {
        this->_console_print("ERR: Allocator out-of-memory during channel sync.");
        return device_status::OUT_OF_MEMORY;
    }
    char *response = response_result.ptr;
    response[0] = '\0';

    requester_status req_get_channels_status = this->requester.get(url, headers, response, RESPONSE_SIZE);
    if (req_get_channels_status != requester_status::SUCCESS) {
        this->_console_print("ERR: HTTP request failed to fetch channels.");
        return device_status::NETWORK_ERROR;
    }

    decltype(this->channels) channels_copy;
    channels_copy.counter = 0;

    const char *response_pos = response;
    while ((response_pos = std::strstr(response_pos, "\"id\":\"")) != nullptr) {
        if (channels_copy.counter >= DISCORD_MAX_CHANNELS) {
            break;
        }

        const char *object_end = find_json_object_end(response_pos);
        if (object_end == nullptr) {
            response_pos++;
            continue;
        }

        u64 id = 0, parent_id = 0;
        i32 type = -1;
        char name[101] = {0};

        if (std::sscanf(response_pos, "\"id\":\"%llu\"", &id) != 1) {
            response_pos++;
            continue;
        }

        const char *object = std::strstr(response_pos + 1, "\"id\":\"");
        const char *type_pos = std::strstr(response_pos, "\"type\":");
        if (type_pos != nullptr && (object == nullptr || type_pos < object)) {
            std::sscanf(type_pos, "\"type\":%d", &type);
        }

        if (type != 0 && type != 4 && type != 5 && type != 15) {
            response_pos++;
            continue;
        }

        const char *name_pos = std::strstr(response_pos, "\"name\":\"");
        if (name_pos != nullptr && name_pos < object_end) {
            name_pos += 8;
            const char *name_end = std::strchr(name_pos, '"');
            if (name_end != nullptr) {
                size_t name_len = (name_end - name_pos);
                if (name_len >= sizeof(name)) {
                    name_len = (sizeof(name) - 1);
                }
                std::strncpy(name, name_pos, name_len);
                name[name_len] = '\0';
            }
        }

        if (name[0] == '\0') {
            response_pos++;
            continue;
        }

        const char *parent_pos = std::strstr(response_pos, "\"parent_id\":\"");
        if (parent_pos != nullptr && (object == nullptr || parent_pos < object)) {
            std::sscanf(parent_pos, "\"parent_id\":\"%llu\"", &parent_id);
        }

        channels_copy.ids[channels_copy.counter] = id;
        std::strncpy(channels_copy.names[channels_copy.counter], name, sizeof(channels_copy.names[channels_copy.counter]) - 1);
        channels_copy.names[channels_copy.counter][sizeof(channels_copy.names[channels_copy.counter]) - 1] = '\0';
        channels_copy.parent_ids[channels_copy.counter] = parent_id;
        channels_copy.counter++;

        response_pos++;
    }
    
    std::memcpy(&this->channels, &channels_copy, sizeof(this->channels));
    
    char message[256];
    std::snprintf(message, sizeof(message), "INFO: %u channels found.", this->channels.counter);
    this->_console_print(message);

    return device_status::SUCCESS;
}

u64 device::_get_channel_id(const char *name) noexcept {
    if (name == nullptr) {
        return 0;
    }

    const char *split_pos = std::strchr(name, '.');
    if (split_pos != nullptr) {
        char category[101] = {0};
        char channel[101] = {0};

        size_t category_len = split_pos - name;
        if (category_len >= sizeof(category)) {
            category_len = sizeof(category) - 1;
        }

        std::strncpy(category, name, category_len);
        std::strncpy(channel, split_pos + 1, sizeof(channel) - 1);

        u64 category_id = 0;
        for (u32 i = 0; i < this->channels.counter; i++) {
            if (this->channels.parent_ids[i] == 0 && std::strcmp(this->channels.names[i], category) == 0) {
                category_id = this->channels.ids[i];
                break;
            }
        }

        if (category_id == 0) {
            return 0;
        }

        for (u32 i = 0; i < this->channels.counter; i++) {
            if (this->channels.parent_ids[i] == category_id && std::strcmp(this->channels.names[i], channel) == 0) {
                return this->channels.ids[i];
            }
        }
    } else {
        for (u32 i = 0; i < this->channels.counter; i++) {
            if (std::strcmp(this->channels.names[i], name) == 0) {
                return this->channels.ids[i];
            }
        }
    }

    return 0;
}

device_status device::_restore_gateway_connection(void) noexcept {
    this->gateway.terminate();

    gateway_status gate_init_status = this->gateway.initialize(this->token);
    if (gate_init_status != gateway_status::SUCCESS) {
        this->_console_print("WARN: Gateway offline.");
        return device_status::NETWORK_ERROR;
    }

    this->is_gw_online = 1;
    this->_console_print("INFO: Gateway connected.");

    return device_status::SUCCESS;
}

device_status device::_restart_messenger(void) noexcept {
    return device_status::SUCCESS;
}

device_status device::_create_p4_ticket(void) noexcept {
    const char *pass = std::getenv("PASS");
    if (pass == nullptr || std::strlen(pass) == 0) {
        this->_console_print("ERR: Missing P4 password.");
        return device_status::MISSING_PASS;
    }

    FILE *pipe;
#ifdef _WIN32
    pipe = _popen("p4 login > NUL 2>&1", "w");
#else
    pipe = popen("p4 login > /dev/null 2>&1", "w");
#endif

    if (pipe == nullptr) {
        return device_status::READ_ERROR;
    }

    std::fprintf(pipe, "%s\n", pass);

    i32 exit_code = 0;
#ifdef _WIN32
    exit_code = _pclose(pipe);
#else
    exit_code = pclose(pipe);
#endif

    if (exit_code != 0) {
        return device_status::READ_ERROR;
    }

    return device_status::SUCCESS;
}

device_status device::_check_p4_commits(const u32 depot_id) noexcept {
    if (depot_id >= this->depots.counter) {
        return device_status::READ_ERROR;
    }

    const char *depot_name = this->depots.paths[depot_id];
    const char *channel_name = this->depots.channels[depot_id];
    const i32 commit_id = this->depots.commit_ids[depot_id];

    char cmd_p4_changes[256]; // find the best size
    std::snprintf(cmd_p4_changes, sizeof(cmd_p4_changes), "p4 -s changes -m 1 -s submitted %s", depot_name);

    FILE *cmd_p4_changes_pipe;
#ifdef _WIN32
    cmd_p4_changes_pipe = _popen(cmd_p4_changes, "r");
#else
    cmd_p4_changes_pipe = popen(cmd_p4_changes, "r");
#endif    
    if (cmd_p4_changes_pipe == nullptr) {
        return device_status::READ_ERROR;
    }

    i32 curr_commit_id = 0;
    u8 saw_error = 0U;
    u8 saw_exit_ok = 0U;
    char cmd_p4_changes_out[256] = {0};

    while (std::fgets(cmd_p4_changes_out, sizeof(cmd_p4_changes_out), cmd_p4_changes_pipe) != nullptr) {
        if (std::strncmp(cmd_p4_changes_out, "error:", 6) == 0) {
            saw_error = 1U;
        } else if (std::strncmp(cmd_p4_changes_out, "info: Change ", 13) == 0) {
            (void) std::sscanf(cmd_p4_changes_out, "info: Change %d on", &curr_commit_id);
        } else if (std::strncmp(cmd_p4_changes_out, "exit: ", 6) == 0) {
            i32 p4_exit = -1;
            if (std::sscanf(cmd_p4_changes_out, "exit: %d", &p4_exit) == 1 && p4_exit == 0) {
                saw_exit_ok = 1U;
            }
        }
    }

#ifdef _WIN32
    _pclose(cmd_p4_changes_pipe);
#else
    pclose(cmd_p4_changes_pipe);
#endif

    if (saw_error || !saw_exit_ok) {
        return device_status::READ_ERROR;
    }
    if (curr_commit_id == 0 || curr_commit_id <= commit_id) {
        return device_status::SUCCESS;
    }

    if (commit_id < 0) {
        this->depots.commit_ids[depot_id] = curr_commit_id;
        (void) this->_save_state();
        return device_status::SUCCESS;
    }

    char cmd_p4_desc[128];
    std::snprintf(cmd_p4_desc, sizeof(cmd_p4_desc), "p4 -Ztag -F \"%%desc%%\" describe -s %d", curr_commit_id);
    
    FILE *cmd_p4_desc_pipe;
#ifdef _WIN32
        cmd_p4_desc_pipe = _popen(cmd_p4_desc, "r");
#else
        cmd_p4_desc_pipe = popen(cmd_p4_desc, "r");
#endif
    if (cmd_p4_desc_pipe == nullptr) {
        return device_status::READ_ERROR;
    }
    
    constexpr u32 CONTENT_SIZE = 1024U;
    constexpr u32 MESSAGE_SIZE = 1536U;

    linear_scope scope(this->allocator);

    allocator_result<char> content_alloc_result = this->allocator.allocate<char>(CONTENT_SIZE);
    allocator_result<char> message_alloc_result = this->allocator.allocate<char>(MESSAGE_SIZE);
    if (content_alloc_result.status != allocator_status::SUCCESS || message_alloc_result.status != allocator_status::SUCCESS) {
#ifdef _WIN32
        _pclose(cmd_p4_desc_pipe);
#else
        pclose(cmd_p4_desc_pipe);
#endif
        return device_status::OUT_OF_MEMORY;
    }

    char *content = content_alloc_result.ptr;
    char *message = message_alloc_result.ptr;
    content[0] = '\0'; message[0] = '\0';

    char line[256];
    u32 position = 0;
    while (std::fgets(line, sizeof(line), cmd_p4_desc_pipe) != nullptr) {
        size_t line_len = std::strlen(line);
        while (line_len > 0 && (line[line_len - 1] == '\n' || line[line_len - 1] == '\r')) {
            line[line_len - 1] = '\0';
            line_len--;
        }

        if (line_len == 0) {
            continue;
        }

        char *line_start = line;
        while (*line_start == ' ' || *line_start == '\t') {
            line_start++;
        }

        if (*line_start != '-') {
            position += std::snprintf(content + position, CONTENT_SIZE - position, "- %s\\n", line_start);
        } else {
            position += std::snprintf(content + position, CONTENT_SIZE - position, "%s\\n", line_start);
        }
    }

#ifdef _WIN32
        _pclose(cmd_p4_desc_pipe);
#else
        pclose(cmd_p4_desc_pipe);
#endif

    const i32 next_changelog_id = this->depots.changelog_ids[depot_id] + 1;
    std::snprintf(message, MESSAGE_SIZE, "CHANGELOG #%d\\n%s", next_changelog_id, content);

    u64 channel_id = this->_get_channel_id(channel_name);
    if (channel_id != 0) {
        messenger_status msg_send_status = this->messenger.send(channel_id, message);
        if (msg_send_status == messenger_status::SUCCESS) {
            this->depots.changelog_ids[depot_id] = next_changelog_id;
        }
    }

    this->depots.commit_ids[depot_id] = curr_commit_id;
    if (curr_commit_id > this->depots.backup_ids[depot_id]) {
        {
            std::lock_guard<std::mutex> lock(this->lock);
            set_flag(this->depots.flags[depot_id], static_cast<u8>(depot_flag::NEEDS_BACKUP));
        }
    }
    (void) this->_save_state();

    return device_status::SUCCESS;
}

device_status device::_restore_p4_depots(void) noexcept {
    u32 inactive_depots = 0U;
    {
        std::lock_guard<std::mutex> lock(this->lock);
        for (u32 i = 0U; i < this->depots.counter; i++) {
            if (!has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE))) {
                inactive_depots++;
            }
        }
    }

    if (inactive_depots == 0U) {
        return device_status::SUCCESS;
    }

    switch (device_status dev_create_ticket_status = this->_create_p4_ticket()) {
        case device_status::SUCCESS:
            this->is_p4_authed = 1U;
            this->last_p4_login = chrono::steady_clock::now();
            this->_console_print("INFO: P4 authorized.");
            break;
        case device_status::READ_ERROR:
            this->is_p4_authed = 0U;
            this->_console_print("WARN: P4 auth failed.");
            return device_status::AUTH_FAILED;
    }

    u32 restored_depots = 0U;
    for (u32 i = 0U; i < this->depots.counter; i++) {
        u8 is_active = 0;
        {
            std::lock_guard<std::mutex> lock(this->lock);
            is_active = has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
        }
        if (is_active) {
            continue;
        }

        if (this->_check_p4_commits(i) == device_status::SUCCESS) {
            {
                std::lock_guard<std::mutex> lock(this->lock);
                set_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE));
            }
            restored_depots++;

            char message[256];
            std::snprintf(message, sizeof(message), "INFO: Depot %s activated.", this->depots.paths[i]);
            this->_console_print(message);
        }
    }

    if (restored_depots == 0U) {
        this->_console_print("INFO: No inactive depots have been restored.");
    }

    return device_status::SUCCESS;
}

device_status device::_backup_p4_depots(void) noexcept {
    if (!this->is_p4_authed) {
        return device_status::AUTH_FAILED;
    }

    {
        std::lock_guard<std::mutex> lock(this->lock);
        for (u32 i = 0; i < this->depots.counter; i++) {
            if (!has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::ACTIVE))
                || !has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::NEEDS_BACKUP))
                || has_flag(this->depots.flags[i], static_cast<u8>(depot_flag::BACKING_UP))) {
                    continue;
            }
            
            //,.
        }
    }

    return device_status::SUCCESS;
}

u32 device::_get_p4_depot_size(const char *depot) noexcept {
    if (depot == nullptr || !this->is_p4_authed) {
        return 0;
    }

    char command[128];
    std::snprintf(command, sizeof(command), "p4 sizes -as %s", depot);

    FILE *pipe;
#ifdef _WIN32
    pipe = _popen(command, "r");
#else
    pipe = popen(command, "r");
#endif
    if (pipe == nullptr) {
        return 0;
    }

    u64 size = 0ULL;
    size_t len = std::strlen(depot);
    char output[256] = {0};
    while (std::fgets(output, sizeof(output), pipe) != nullptr) {
        if (std::strncmp(output, depot, len) != 0) {
            continue;
        } else {
            (void) std::sscanf(output, "%*s %*d files %llu bytes", &size);
            break;
        }
    }
#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    return size;
}

i32 main(void) {
    // (void) std::setvbuf(stdout, nullptr, _IONBF, 0U);

    static device device;
    device_status dev_init_status = device.initialize();
    if (dev_init_status != device_status::SUCCESS) {
        return 1;
    }

    device.tick();
    device.terminate();
    
    return 0;
}