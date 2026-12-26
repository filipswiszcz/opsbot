#ifndef HOR_REQUESTER_H
#define HOR_REQUESTER_H

#include <atomic>

#include "common.h"

enum class requester_status : u8 {
    SUCCESS = 0,
    INIT_FAILED,
    HTTP_FAILED,
    IO_FAILED
};

class requester {
public:
    [[nodiscard]] requester_status initialize(void) noexcept;
    void terminate(void) noexcept;

    [[nodiscard]] requester_status get(const char *url, const char *headers, char *response, u32 response_size) noexcept;
    [[nodiscard]] requester_status post(const char *url, const char *headers, const char *data, const u32 data_size) noexcept;
    [[nodiscard]] requester_status post(const char *url, const char *headers, const char *data, const u32 data_size, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size) noexcept; // merge with the above son
    [[nodiscard]] requester_status put(const char *url, const char *headers, const char *data, const u32 data_size, char *response = nullptr, u32 response_size = 0U) noexcept;
    [[nodiscard]] requester_status put(const char *url, const char *headers, std::FILE *file, const u64 file_size, char *response = nullptr, u32 response_size = 0U) noexcept;
private:
    std::atomic<u8> is_initialized{0U};

#ifdef _WIN32
    static constexpr u32 CHUNK_SIZE = 64U * KiB;

    struct win32_handles {
        void *session{nullptr};
        void *connection{nullptr};
        void *request{nullptr};
    };

    static void _close_win32(win32_handles &handles) noexcept;

    [[nodiscard]] requester_status _open_win32(const char *url, const wchar_t *method, const u32 send_timeout, const u32 recv_timeout, win32_handles &handles) noexcept;
    [[nodiscard]] requester_status _read_headers_win32(void *request, char *headers, u32 headers_size) noexcept;
    [[nodiscard]] requester_status _read_body_win32(void *request, char *body, u32 body_size) noexcept;

    [[nodiscard]] requester_status _get_win32(const char *url, const char *headers, char *response, u32 response_size) noexcept;
    [[nodiscard]] requester_status _post_win32(const char *url, const char *headers, const char *data, const u32 data_size) noexcept;
    [[nodiscard]] requester_status _post_win32(const char *url, const char *headers, const char *data, const u32 data_size, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size) noexcept;
    [[nodiscard]] requester_status _put_win32(const char *url, const char *headers, const char *data, const u32 data_size, char *response, u32 response_size) noexcept;
    [[nodiscard]] requester_status _put_win32(const char *url, const char *headers, std::FILE *file, const u64 file_size, char *response, u32 response_size) noexcept;
#else
    struct linux_response {
        char *headers{nullptr};
        char *body{nullptr};
        u32 headers_size{0U};
        u32 headers_offset{0U};
        u32 body_size{0U};
        u32 body_offset{0U};
    };

    struct linux_handles {
        void *session{nullptr};
        void *headers{nullptr};
        linux_response response{};
    };

    static void _close_linux(linux_handles &handles) noexcept;

    static size_t _read_headers_linux(char *response, size_t element_size, size_t element_count, void *context) noexcept;
    static size_t _read_body_linux(char *response, size_t element_size, size_t element_count, void *context) noexcept;

    [[nodiscard]] requester_status _open_linux(const char *url, const char *headers, const u32 connection_timeout, const u32 total_timeout, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size, linux_handles &handles) noexcept;
    [[nodiscard]] void *_prepare_headers_linux(const char *headers) noexcept;
    [[nodiscard]] requester_status _transfer_linux(linux_handles &handles) noexcept;

    [[nodiscard]] requester_status _get_linux(const char *url, const char *headers, char *response, u32 response_size) noexcept;
    [[nodiscard]] requester_status _post_linux(const char *url, const char *headers, const char *data, const u32 data_size) noexcept;
    [[nodiscard]] requester_status _post_linux(const char *url, const char *headers, const char *data, const u32 data_size, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size) noexcept;
    [[nodiscard]] requester_status _put_linux(const char *url, const char *headers, const char *data, const u32 data_size, char *response = nullptr, u32 response_size = 0U) noexcept;
    [[nodiscard]] requester_status _put_linux(const char *url, const char *headers, std::FILE *file, const u64 file_size, char *response = nullptr, u32 response_size = 0U) noexcept;
#endif
};

#endif // !HOR_REQUESTER_H