#include <cstring>

#ifdef _WIN32
    #include <windows.h>
    #include <winhttp.h>

    #pragma comment(lib, "winhttp.lib")
#else
    #include <curl/curl.h>
#endif

#include "requester.h"

requester_status requester::initialize(void) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) != 0U) {
        return requester_status::SUCCESS;
    }

#ifndef _WIN32
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        return requester_status::INIT_FAILED;
    }
#endif

    this->is_initialized.store(1U, std::memory_order_release);

    return requester_status::SUCCESS;
}

void requester::terminate(void) noexcept {
    if (this->is_initialized.exchange(0U, std::memory_order_acq_rel) == 0U) {
        return;
    }

#ifndef _WIN32
    curl_global_cleanup();
#endif
}

requester_status requester::get(const char *url, const char *headers, char *response, u32 response_size) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) == 0U) {
        return requester_status::INIT_FAILED;
    }

    if (url == nullptr || headers == nullptr || response == nullptr || response_size == 0) {
        return requester_status::HTTP_FAILED;
    }

    response[0] = '\0';

#ifdef _WIN32
    return _get_win32(url, headers, response, response_size);
#else
    return _get_linux(url, headers, response, response_size);
#endif
}

requester_status requester::post(const char *url, const char *headers, const char *data, const u32 data_size) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) == 0U) {
        return requester_status::INIT_FAILED;
    }

    if (url == nullptr || headers == nullptr || data == nullptr || data_size == 0) {
        return requester_status::HTTP_FAILED;
    }

#ifdef _WIN32
    return _post_win32(url, headers, data, data_size);
#else
    return _post_linux(url, headers, data, data_size);
#endif
}

requester_status requester::post(const char *url, const char *headers, const char *data, const u32 data_size, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) == 0U) {
        return requester_status::INIT_FAILED;
    }

    if (url == nullptr || headers == nullptr || data == nullptr || data_size == 0) {
        return requester_status::HTTP_FAILED;
    }

    if ((response_headers != nullptr && response_headers_size == 0U) || (response_body != nullptr && response_body_size == 0U)) {
        return requester_status::HTTP_FAILED;
    }

    if (response_headers != nullptr) {
        response_headers[0] = '\0';
    }

    if (response_body != nullptr) {
        response_body[0] = '\0';
    }

#ifdef _WIN32
    return _post_win32(url, headers, data, data_size, response_headers, response_headers_size, response_body, response_body_size);
#else
    return _post_linux(url, headers, data, data_size);
#endif
}

requester_status requester::put(const char *url, const char *headers, const char *data, const u32 data_size, char *response, u32 response_size) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) == 0U) {
        return requester_status::INIT_FAILED;
    }

    if (url == nullptr || headers == nullptr || data == nullptr || data_size == 0) {
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr && response_size == 0U) {
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr) {
        response[0] = '\0';
    }

#ifdef _WIN32
    return _put_win32(url, headers, data, data_size, response, response_size);
#else
    return requester_status::SUCCESS;
#endif
}

requester_status requester::put(const char *url, const char *headers, std::FILE *file, const u32 file_size, char *response, u32 response_size) noexcept {
    if (this->is_initialized.load(std::memory_order_acquire) == 0U) {
        return requester_status::INIT_FAILED;
    }
    
    if (url == nullptr || headers == nullptr || file == nullptr || file_size == 0) {
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr && response_size == 0U) {
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr) {
        response[0] = '\0';
    }

#ifdef _WIN32
    return _put_win32(url, headers, file, file_size, response, response_size);
#else
    return requester_status::SUCCESS;
#endif
}

#ifdef _WIN32

void requester::_close_win32(win32_handles &handles) noexcept {
    if (handles.request != nullptr) {
        (void) WinHttpCloseHandle(static_cast<HINTERNET>(handles.request));
        handles.request = nullptr;
    }
    if (handles.connection != nullptr) {
        (void) WinHttpCloseHandle(static_cast<HINTERNET>(handles.connection));
        handles.connection = nullptr;
    }
    if (handles.session != nullptr) {
        (void) WinHttpCloseHandle(static_cast<HINTERNET>(handles.session));
        handles.session = nullptr;
    }
}

requester_status requester::_open_win32(const char *url, const wchar_t *method, const u32 send_timeout, const u32 recv_timeout, win32_handles &handles) noexcept {
    handles = {};

    wchar_t url_utf16[2048]{};
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, url_utf16, static_cast<i32>(sizeof(url_utf16) / sizeof(url_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    wchar_t host[512]{}, path[2048]{};
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.lpszHostName = host;
    components.dwHostNameLength = static_cast<DWORD>(sizeof(host) / sizeof(host[0]));
    components.lpszUrlPath = path;
    components.dwUrlPathLength = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));

    if (!WinHttpCrackUrl(url_utf16, 0, 0, &components) || components.nScheme != INTERNET_SCHEME_HTTPS) {
        return requester_status::HTTP_FAILED;
    }

    HINTERNET session = WinHttpOpen(L"HOR/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == nullptr) {
        return requester_status::HTTP_FAILED;
    }

    (void) WinHttpSetTimeouts(session, 10000, 10000, static_cast<i32>(send_timeout), static_cast<i32>(recv_timeout));

    HINTERNET connection = WinHttpConnect(session, host, components.nPort, 0);
    if (connection == nullptr) {
        (void) WinHttpCloseHandle(session);
        return requester_status::HTTP_FAILED;
    }

    HINTERNET request = WinHttpOpenRequest(connection, method, path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request == nullptr) {
        (void) WinHttpCloseHandle(connection);
        (void) WinHttpCloseHandle(session);
        return requester_status::HTTP_FAILED;
    }

    handles.session = session;
    handles.connection = connection;
    handles.request = request;

    return requester_status::SUCCESS;
}

requester_status requester::_read_headers_win32(void *request, char *headers, u32 headers_size) noexcept {
    wchar_t headers_utf16[4096]{};
    DWORD size = sizeof(headers_utf16) - sizeof(wchar_t);
    if (!WinHttpQueryHeaders(static_cast<HINTERNET>(request), WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, headers_utf16, &size, WINHTTP_NO_HEADER_INDEX)) {
        return requester_status::HTTP_FAILED;
    }

    if (WideCharToMultiByte(CP_UTF8, 0, headers_utf16, -1, headers, static_cast<i32>(headers_size), nullptr, nullptr) == 0) {
        headers[0] = '\0';
        return requester_status::HTTP_FAILED;
    }

    return requester_status::SUCCESS;
}

requester_status requester::_read_body_win32(void *request, char *body, u32 body_size) noexcept {
    DWORD size = 0;
    u32 offset = 0;
    do {
        size = 0;
        if (!WinHttpQueryDataAvailable(static_cast<HINTERNET>(request), &size)) {
            return requester_status::HTTP_FAILED;
        }

        if (size == 0) {
            break;
        }

        if (offset + size >= body_size) {
            return requester_status::HTTP_FAILED;
        }

        DWORD data = 0;
        if (!WinHttpReadData(static_cast<HINTERNET>(request), body + offset, size, &data)) {
            return requester_status::HTTP_FAILED;
        }

        offset += static_cast<u32>(data);
        body[offset] = '\0';
    } while (size > 0);

    return requester_status::SUCCESS;
}

requester_status requester::_get_win32(const char *url, const char *headers, char *response, u32 response_size) noexcept {
    wchar_t headers_utf16[2048]{};
    if (MultiByteToWideChar(CP_UTF8, 0, headers, -1, headers_utf16, static_cast<i32>(sizeof(headers_utf16) / sizeof(headers_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    win32_handles handles = {};
    requester_status open_status = this->_open_win32(url, L"GET", 30000U, 30000U, handles);
    if (open_status != requester_status::SUCCESS) {
        return open_status;
    }    

    const BOOL is_sent = WinHttpSendRequest(static_cast<HINTERNET>(handles.request), headers_utf16, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (!is_sent || !WinHttpReceiveResponse(static_cast<HINTERNET>(handles.request), nullptr)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    DWORD status_code = 0, status_size = sizeof(status_code);
    const BOOL has_status = WinHttpQueryHeaders(static_cast<HINTERNET>(handles.request), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (!has_status || status_code < 200 || status_code >= 300) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    requester_status read_body_status = this->_read_body_win32(handles.request, response, response_size);
    if (read_body_status != requester_status::SUCCESS) {
        this->_close_win32(handles);
        return read_body_status;
    }

    this->_close_win32(handles);
        
    return requester_status::SUCCESS;
}

requester_status requester::_post_win32(const char *url, const char *headers, const char *data, const u32 data_size) noexcept {
    wchar_t headers_utf16[2048]{}; // should i use allocator here?
    if (MultiByteToWideChar(CP_UTF8, 0, headers, -1, headers_utf16, static_cast<i32>(sizeof(headers_utf16) / sizeof(headers_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    win32_handles handles = {};
    requester_status open_status = this->_open_win32(url, L"POST", 30000U, 30000U, handles);
    if (open_status != requester_status::SUCCESS) {
        return open_status;
    }  

    const BOOL is_sent = WinHttpSendRequest(static_cast<HINTERNET>(handles.request), headers_utf16, static_cast<DWORD>(-1L), const_cast<char*>(data), data_size, data_size, 0);
    if (!is_sent || !WinHttpReceiveResponse(static_cast<HINTERNET>(handles.request), nullptr)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    DWORD status_code = 0, status_size = sizeof(status_code);
    const BOOL has_status = WinHttpQueryHeaders(static_cast<HINTERNET>(handles.request), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (!has_status || status_code < 200 || status_code >= 300) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    //..

    this->_close_win32(handles);

    return requester_status::SUCCESS;
}

requester_status requester::_post_win32(const char *url, const char *headers, const char *data, const u32 data_size, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size) noexcept {
    wchar_t headers_utf16[2048]{};
    if (MultiByteToWideChar(CP_UTF8, 0, headers, -1, headers_utf16, static_cast<i32>(sizeof(headers_utf16) / sizeof(headers_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    win32_handles handles = {};
    requester_status open_status = this->_open_win32(url, L"POST", 30000U, 30000U, handles);
    if (open_status != requester_status::SUCCESS) {
        return open_status;
    }  

    const BOOL is_sent = WinHttpSendRequest(static_cast<HINTERNET>(handles.request), headers_utf16, static_cast<DWORD>(-1L), const_cast<char*>(data), data_size, data_size, 0);
    if (!is_sent || !WinHttpReceiveResponse(static_cast<HINTERNET>(handles.request), nullptr)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    DWORD status_code = 0, status_size = sizeof(status_code);
    const BOOL has_status = WinHttpQueryHeaders(static_cast<HINTERNET>(handles.request), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (!has_status || status_code < 200 || status_code >= 300) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    if (response_headers != nullptr && response_headers_size > 0U) {
        requester_status read_headers_status = this->_read_headers_win32(handles.request, response_headers, response_headers_size);
        if (read_headers_status != requester_status::SUCCESS) {
            this->_close_win32(handles);
            return read_headers_status;
        }
    }

    if (response_body != nullptr && response_body_size > 0U) {
        requester_status read_body_status = this->_read_body_win32(handles.request, response_body, response_body_size);
        if (read_body_status != requester_status::SUCCESS) {
            this->_close_win32(handles);
            return read_body_status;
        }
    }

    this->_close_win32(handles);

    return requester_status::SUCCESS;
}

requester_status requester::_put_win32(const char *url, const char *headers, const char *data, const u32 data_size, char *response, u32 response_size) noexcept {
    wchar_t headers_utf16[2048]{};
    if (MultiByteToWideChar(CP_UTF8, 0, headers, -1, headers_utf16, static_cast<i32>(sizeof(headers_utf16) / sizeof(headers_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    win32_handles handles = {};
    requester_status open_status = this->_open_win32(url, L"PUT", 60000U, 60000U, handles);
    if (open_status != requester_status::SUCCESS) {
        return open_status;
    }

    const BOOL is_sent = WinHttpSendRequest(static_cast<HINTERNET>(handles.request), headers_utf16, static_cast<DWORD>(-1L), const_cast<char*>(data), data_size, data_size, 0);
    if (!is_sent || !WinHttpReceiveResponse(static_cast<HINTERNET>(handles.request), nullptr)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    DWORD status_code = 0, status_size = sizeof(status_code);
    const BOOL has_status = WinHttpQueryHeaders(static_cast<HINTERNET>(handles.request), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (!has_status || status_code < 200 || status_code >= 300) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr && response_size > 0U) {
        requester_status read_body_status = this->_read_body_win32(handles.request, response, response_size);
        if (read_body_status != requester_status::SUCCESS) {
            this->_close_win32(handles);
            return read_body_status;
        }
    }

    this->_close_win32(handles);

    return requester_status::SUCCESS;
}

requester_status requester::_put_win32(const char *url, const char *headers, std::FILE *file, const u32 file_size, char *response, u32 response_size) noexcept {
    wchar_t headers_utf16[2048]{};
    if (MultiByteToWideChar(CP_UTF8, 0, headers, -1, headers_utf16, static_cast<i32>(sizeof(headers_utf16) / sizeof(headers_utf16[0]))) == 0) {
        return requester_status::HTTP_FAILED;
    }

    win32_handles handles = {};
    requester_status open_status = this->_open_win32(url, L"PUT", 60000U, 120000U, handles);
    if (open_status != requester_status::SUCCESS) {
        return open_status;
    }

    const DWORD length = (file_size <= 0xFFFFFFFFULL) ? static_cast<DWORD>(file_size) : WINHTTP_IGNORE_REQUEST_TOTAL_LENGTH;
    if (!WinHttpSendRequest(static_cast<HINTERNET>(handles.request), headers_utf16, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, length, 0)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    u8 chunk[CHUNK_SIZE];
    u64 current_size = file_size;
    while (current_size > 0ULL) {
        const size_t elems = std::fread(chunk, 1U, ((current_size < CHUNK_SIZE) ? static_cast<u32>(current_size) : CHUNK_SIZE), file);
        if (elems == 0U) {
            this->_close_win32(handles);
            return requester_status::IO_FAILED;
        }

        u32 offset = 0U;
        while (offset < static_cast<u32>(elems)) {
            DWORD bytes = 0;
            if (!WinHttpWriteData(static_cast<HINTERNET>(handles.request), chunk + offset, static_cast<DWORD>(elems - offset), &bytes) || bytes == 0) {
                this->_close_win32(handles);
                return requester_status::HTTP_FAILED;
            }
            offset += static_cast<u32>(bytes);
        }

        current_size -= static_cast<u64>(elems);
    }

    if (!WinHttpReceiveResponse(static_cast<HINTERNET>(handles.request), nullptr)) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    DWORD status_code = 0, status_size = sizeof(status_code);
    const BOOL has_status = WinHttpQueryHeaders(static_cast<HINTERNET>(handles.request), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX);
    if (!has_status || status_code < 200 || status_code >= 300) {
        this->_close_win32(handles);
        return requester_status::HTTP_FAILED;
    }

    if (response != nullptr && response_size > 0U) {
        requester_status read_body_status = this->_read_body_win32(handles.request, response, response_size);
        if (read_body_status != requester_status::SUCCESS) {
            this->_close_win32(handles);
            return read_body_status;
        }
    }

    this->_close_win32(handles);

    return requester_status::SUCCESS;
}

#else // LINUX

void requester::_close_linux(linux_handles &handles) noexcept {
    if (handles.headers != nullptr) {
        curl_slist_free_all(static_cast<curl_slist*>(handles.headers));
        handles.headers = nullptr;
    }
    if (handles.session != nullptr) {
        curl_easy_cleanup(static_cast<CURL*>(handles.session));
        handles.session = nullptr;
    }
}

size_t requester::_read_headers_linux(char *response, size_t element_size, size_t element_count, void *context) noexcept {
    if (element_size == 0 || element_count == 0) {
        return 0U;
    }

    size_t size = (element_size * element_count);

    linux_response *data = static_cast<linux_response*>(context);
    if (handles == nullptr || data->headers == nullptr || data->headers_size == 0U) {
        return size;
    }

    if (size >= data->headers_size || data->headers_offset >= (data->headers_size - size)) {
        return 0U;
    }

    std::memcpy((data->headers + data->headers_offset), response, size);
    data->headers_offset += static_cast<u32>(size);
    data->headers[data->headers_offset] = '\0';

    return size;
}

size_t requester::_read_body_linux(char *response, size_t element_size, size_t element_count, void *context) noexcept {
    if (element_size == 0 || element_count == 0) {
        return 0U;
    }

    size_t size = (element_size * element_count);

    linux_response *data = static_cast<linux_response*>(context);
    if (data == nullptr || data->body == nullptr || data->body_size == 0U) {
        return size;
    }

    if (size >= data->body_size || data->body_offset >= (data->body_size - size)) {
        return 0U;
    }

    std::memcpy((data->body + handles->body_offset), response, size);
    data->body_offset += static_cast<u32>(size);
    data->body[data->body_offset] = '\0';

    return size;
}

void *requester:: _prepare_headers_linux(const char *headers) noexcept {
    if (headers == nullptr) {
        return nullptr;
    }

    u32 length = 0U;
    for (u32 i = 0U; i < 2048U; i++) {
        if (headers[i] == '\0') {
            length = i;
            break;
        }
    }

    if (length == 0) {
        return nullptr;
    }

    curl_slist *list = nullptr;
    char line[2048]{};
    u32 cursor = 0;
    for (u32 i = 0; i < 32U && cursor < length; i++) {
        while (cursor < length && (headers[cursor] == '\r' || headers[cursor] == '\n')) {
            cursor++;
        }

        if (cursor >= length) {
            break;
        }

        const u32 marker = cursor;
        while (cursor < length && headers[cursor] !='\r' && headers[cursor] != '\n') {
            cursor++;
        }

        const u32 offset = cursor - marker;
        if (offset == 0U || offset >= sizeof(line)) {
            curl_slist_free_all(list);
            return nullptr;
        }

        std::memcpy(line, headers + marker, offset);
        line[offset] = '\0';
        
        curl_slist *header = curl_slist_append(list, line);
        if (header == nullptr) {
            curl_slist_free_all(list);
            return nullptr;
        }

        list = header;
    }

    while (cursor < length && (headers[cursor] == '\r' || headers[cursor] == '\n')) {
        cursor++;
    }

    if (cursor < length) {
        curl_slist_free_all(list);
        return nullptr;
    }

    return list;
}

requester_status requester::_transfer_linux(linux_handles &handles) noexcept {
    CURL *session = static_cast<CURL*>(handles.session);
    if (curl_easy_perform(session) != CURLE_OK) {
        return requester_status::HTTP_FAILED;
    }

    long code = 0L;
    if (curl_easy_getinfo(session, CURLINFO_RESPONSE_CODE, &code) != CURLE_OK) {
        return requester_status::HTTP_FAILED;
    }

    if (code < 200L || code > 299) {
        return requester_status::HTTP_FAILED;
    }

    return requester_status::SUCCESS;
}

requester_status requester::_open_linux(const char *url, const char *headers, const u32 connection_timeout, const u32 total_timeout, char *response_headers, u32 response_headers_size, char *response_body, u32 response_body_size, linux_handles &handles) noexcept {
    handles = {};

    if (std::strncmp(url, "https://", 8U) != 0) {
        return requester_status::HTTP_FAILED;
    }

    if (response_headers != nullptr && response_headers_size > 0U) {
        response_headers[0] = '\0';
        handles.response.headers = response_headers;
        handles.response.headers_size = response_headers_size;
    }
    if (response_body != nullptr && response_body_size > 0U) {
        response_body[0] = '\0';
        handles.response.body = response_body;
        handles.response.body_size = response_body_size;
    }

    CURL *session = curl_easy_init();
    if (session == nullptr) {
        return requester_status::HTTP_FAILED;
    }
    handles.session = session;

    handles.headers = this->_prepare_headers_linux(headers);
    if (handles.headers == nullptr) {
        curl_easy_cleanup(handles.session);
        return requester_status::HTTP_FAILED;
    }

    CURLcode code = curl_easy_setopt(session, CURLOPT_URL, url);
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_USERAGENT, "HOR/1.0");
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_HTTPHEADER, static_cast<curl_slist*>(handles.headers));
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_PROTOCOLS_STR, "https");
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_HEADERFUNCTION, &requester::_read_headers_linux);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_HEADERDATA, &handles.response);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_WRITEFUNCTION, &requester::_read_body_linux);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_WRITEDATA, &handles.response);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_NOSIGNAL, 1L);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(connection_timeout));
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(session, CURLOPT_TIMEOUT_MS, static_cast<long>(total_timeout));
    }

    if (code != CURLE_OK) {
        this->_close_linux(handles);
        return requester_status::HTTP_FAILED;
    }

    return requester_status::SUCCESS;
}

requester_status requester::_get_linux(const char *url, const char *headers, char *response, u32 response_size) noexcept {
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        return requester_status::INIT_FAILED;
    }

    char headers_copy[2048];
    std::strncpy(headers_copy, headers, sizeof(headers_copy) - 1);
    headers_copy[sizeof(headers_copy) - 1] = '\0';

    curl_slist *headers_formatted = nullptr;
    char *header_token = std::strtok(headers_copy, "\r\n");
    while (header_token != nullptr) {
        headers_formatted = curl_slist_append(headers_formatted, header_token);
        header_token = std::strtok(nullptr, "\r\n");
    }

    if (headers_formatted == nullptr) {
        curl_easy_cleanup(curl);
        return requester_status::INIT_FAILED;
    }

    struct curl_write_context {
        char *data;
        u32 size;
        u32 offset;
    };

    using write_fn_t = size_t(*) (char*, size_t, size_t, void*);
    const write_fn_t write_fn = +[](char* ptr, size_t elem_size, size_t elem_count, void *data) noexcept -> size_t {
        curl_write_context *context = static_cast<curl_write_context*>(data);
        
        size_t size = elem_size * elem_count;
        if (context->offset + size < context->size) {
            std::memcpy(context->data + context->offset, ptr, size);
            context->offset += size;
            context->data[context->offset] = '\0';
            return size;
        }

        return 0;
    };

    curl_write_context context = {
        response,
        response_size,
        0
    };

    CURLcode code = curl_easy_setopt(curl, CURLOPT_URL, url);
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_USERAGENT, "HOR/1.0");
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers_formatted);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_HTTPGET, 1);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_fn);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_WRITEDATA, &context);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1);
    }
    if (code == CURLE_OK) {
        code = curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30);
    }

    if (code != CURLE_OK) {
        curl_slist_free_all(headers_formatted);
        curl_easy_cleanup(curl);
        return requester_status::HTTP_FAILED; // need other error here
    }

    long status_code = 0;
    code = curl_easy_perform(curl);
    if (code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
    }

    curl_slist_free_all(headers_formatted);
    curl_easy_cleanup(curl);

    if (code != CURLE_OK || status_code < 200 || status_code >= 300) {
        return requester_status::HTTP_FAILED;
    }

    return requester_status::SUCCESS;
}

requester_status requester::_post_linux(const char *url, const char *headers, const char *data, const u32 data_size) noexcept {
    if (url == nullptr || headers == nullptr || data == nullptr || data_size == 0) {
        return requester_status::HTTP_FAILED;
    }

    if (std::strncmp(url, "https://", 8) != 0) {
        return requester_status::HTTP_FAILED;
    }

    CURL *session = curl_easy_init();
    if (session == nullptr) {
        return requester_status::INIT_FAILED;
    }

    char headers_copy[256];
    std::strncpy(headers_copy, headers, sizeof(headers_copy) - 1);
    headers_copy[sizeof(headers_copy) - 1] = '\0';

    curl_slist *headers_formatted = nullptr;
    char *header_token = std::strtok(headers_copy, "\r\n");
    while (header_token != nullptr) {
        headers_formatted = curl_slist_append(headers_formatted, header_token);
        header_token = std::strtok(nullptr, "\r\n");
    }

    if (headers_formatted == nullptr) {
        curl_easy_cleanup(session);
        return requester_status::INIT_FAILED;
    }

    using write_fn_t = size_t(*) (char*, size_t, size_t, void*);
    const write_fn_t discard_body = +[](char*, size_t elem_size, size_t elem_count, void*) noexcept -> size_t {
        return elem_size * elem_count;
    };

    CURLcode result = curl_easy_setopt(session, CURLOPT_URL, url);
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_USERAGENT, "HOR/1.0");
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_HTTPHEADER, headers_formatted);
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_POST, 1);
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_POSTFIELDS, data);
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_POSTFIELDSIZE, static_cast<long>(data_size));
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_PROTOCOLS_STR, "https");
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_WRITEFUNCTION, discard_body);
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_NOSIGNAL, 1);
    }
    if (result == CURLE_OK) {
        result = curl_easy_setopt(session, CURLOPT_TIMEOUT, 30);
    }

    if (result != CURLE_OK) {
        curl_slist_free_all(headers_formatted);
        curl_easy_cleanup(session);
        return requester_status::INIT_FAILED;
    }

    result = curl_easy_perform(session);
    long status_code = 0;
    if (result == CURLE_OK) {
        result = curl_easy_getinfo(session, CURLINFO_RESPONSE_CODE, &status_code);
    }

    curl_slist_free_all(headers_formatted);
    curl_easy_cleanup(session);

    if (result != CURLE_OK || status_code < 200 || status_code >= 300) {
        return requester_status::HTTP_FAILED;
    }

    return requester_status::SUCCESS;
}

#endif