#include "basalt_http.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#elif defined(_WIN32)
#include <chrono>
#include <thread>
#else
#include <arpa/inet.h>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <mutex>
#include <netdb.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#endif

namespace winter {
namespace {

constexpr std::uint64_t kUnknownContentLength =
    std::numeric_limits<std::uint64_t>::max();
constexpr std::uint64_t kCancellationPollMs = 50;

std::uint64_t deadline_after(std::uint64_t start, std::uint64_t duration)
{
    if(start > std::numeric_limits<std::uint64_t>::max() - duration)
        return std::numeric_limits<std::uint64_t>::max();
    return start + duration;
}

bool http_cancelled(const HttpClient & client)
{
    return client.cancel != nullptr && client.cancel->load();
}

#if defined(ESP_PLATFORM) || defined(_WIN32)
bool remaining_time(const HttpClient & client, std::uint64_t & remaining)
{
    const std::uint64_t now = radar_monotonic_ms();
    if(http_cancelled(client) || now >= client.deadline_ms) return false;
    remaining = client.deadline_ms - now;
    return true;
}

int remaining_timeout(const HttpClient & client)
{
    std::uint64_t remaining = 0;
    if(!remaining_time(client, remaining)) return 0;
    return remaining > static_cast<std::uint64_t>(INT_MAX)
               ? INT_MAX
               : static_cast<int>(remaining);
}
#endif

#if !defined(ESP_PLATFORM) && !defined(_WIN32)

bool set_nonblocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool suppress_sigpipe(int fd)
{
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == 0;
#else
    (void)fd;
    return true;
#endif
}

struct DnsAttempt {
    addrinfo * addresses = nullptr;
    std::string host;
    std::string service;
    bool resolved = false;
    bool waiter_active = true;
};

/* getaddrinfo() has no portable timeout or cancellation API. Keep at most one
 * resolver operation in flight and let its owning thread release an abandoned
 * result. Numeric addresses never enter this path. */
class DnsManager {
public:
    static DnsManager * instance()
    {
        /* The manager intentionally has process lifetime: a detached resolver
         * may still be finishing during static destruction. */
        static DnsManager * manager = new (std::nothrow) DnsManager();
        return manager;
    }

    addrinfo * resolve(const char * host, const char * service, bool numeric,
                       std::uint64_t deadline_ms, const std::atomic<bool> * cancel)
    {
        if(host == nullptr || service == nullptr ||
           (cancel != nullptr && cancel->load()) ||
           radar_monotonic_ms() >= deadline_ms) return nullptr;

        if(numeric) {
            addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            hints.ai_protocol = IPPROTO_TCP;
#ifdef AI_NUMERICHOST
            hints.ai_flags |= AI_NUMERICHOST;
#endif
#ifdef AI_NUMERICSERV
            hints.ai_flags |= AI_NUMERICSERV;
#endif
            addrinfo * result = nullptr;
            if(getaddrinfo(host, service, &hints, &result) != 0) return nullptr;
            return result;
        }

        std::shared_ptr<DnsAttempt> attempt;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if(running_) return nullptr;
            try {
                attempt = std::make_shared<DnsAttempt>();
                attempt->host = host;
                attempt->service = service;
            }
            catch(...) {
                return nullptr;
            }
            running_ = true;
        }

        try {
            std::thread([this, attempt]() {
                addrinfo hints{};
                hints.ai_family = AF_UNSPEC;
                hints.ai_socktype = SOCK_STREAM;
                hints.ai_protocol = IPPROTO_TCP;
                addrinfo * result = nullptr;
                const int error = getaddrinfo(attempt->host.c_str(),
                                              attempt->service.c_str(), &hints, &result);
                std::lock_guard<std::mutex> lock(mutex_);
                if(error != 0 && result != nullptr) {
                    freeaddrinfo(result);
                    result = nullptr;
                }
                attempt->addresses = result;
                attempt->resolved = true;
                running_ = false;
                if(!attempt->waiter_active && result != nullptr) {
                    freeaddrinfo(result);
                    attempt->addresses = nullptr;
                }
                condition_.notify_all();
            }).detach();
        }
        catch(...) {
            std::lock_guard<std::mutex> lock(mutex_);
            running_ = false;
            return nullptr;
        }

        std::unique_lock<std::mutex> lock(mutex_);
        while(!attempt->resolved) {
            const std::uint64_t now = radar_monotonic_ms();
            if((cancel != nullptr && cancel->load()) || now >= deadline_ms) {
                attempt->waiter_active = false;
                return nullptr;
            }
            const std::uint64_t remaining = deadline_ms - now;
            const auto wait = std::chrono::milliseconds(
                static_cast<int>(std::min(remaining, kCancellationPollMs)));
            condition_.wait_for(lock, wait);
        }
        addrinfo * result = attempt->addresses;
        attempt->addresses = nullptr;
        attempt->waiter_active = false;
        return result;
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool running_ = false;
};

addrinfo * resolve_addresses(const char * host, const char * service,
                             std::uint64_t deadline_ms,
                             const std::atomic<bool> * cancel)
{
    in_addr ipv4{};
    in6_addr ipv6{};
    const bool numeric = inet_pton(AF_INET, host, &ipv4) == 1 ||
                         inet_pton(AF_INET6, host, &ipv6) == 1;
    DnsManager * manager = DnsManager::instance();
    return manager == nullptr ? nullptr
                              : manager->resolve(host, service, numeric, deadline_ms, cancel);
}

bool wait_for_fd(int fd, short events, std::uint64_t deadline_ms,
                 const std::atomic<bool> * cancel = nullptr)
{
    for(;;) {
        const std::uint64_t now = radar_monotonic_ms();
        if((cancel != nullptr && cancel->load()) || now >= deadline_ms) return false;
        const std::uint64_t remaining = deadline_ms - now;
        const int timeout = static_cast<int>(std::min(remaining, kCancellationPollMs));
        pollfd descriptor{};
        descriptor.fd = fd;
        descriptor.events = events;
        const int result = poll(&descriptor, 1, timeout);
        if(result > 0) {
            if(cancel != nullptr && cancel->load()) return false;
            return (descriptor.revents & (events | POLLERR | POLLHUP)) != 0;
        }
        if(result == 0) continue;
        if(errno != EINTR) return false;
    }
}

bool connect_nonblocking(int fd, const sockaddr * address, socklen_t length,
                         std::uint64_t deadline_ms, const std::atomic<bool> * cancel)
{
    if(cancel != nullptr && cancel->load()) return false;
    if(connect(fd, address, length) == 0) return true;
    if(errno != EINPROGRESS && errno != EWOULDBLOCK) return false;
    if(!wait_for_fd(fd, POLLOUT, deadline_ms, cancel)) return false;
    int error = 0;
    socklen_t error_size = sizeof(error);
    return getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_size) == 0 &&
           error == 0;
}

bool send_all(int fd, const char * data, std::size_t size,
              std::uint64_t deadline_ms, const std::atomic<bool> * cancel)
{
    std::size_t sent = 0;
    while(sent < size) {
        if((cancel != nullptr && cancel->load()) ||
           !wait_for_fd(fd, POLLOUT, deadline_ms, cancel)) return false;
#ifdef MSG_NOSIGNAL
        const ssize_t result = send(fd, data + sent, size - sent, MSG_NOSIGNAL);
#else
        const ssize_t result = send(fd, data + sent, size - sent, 0);
#endif
        if(result > 0) {
            sent += static_cast<std::size_t>(result);
            continue;
        }
        if(result < 0 && errno == EINTR) continue;
        if(result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
    return true;
}

char lower_ascii(char value)
{
    return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a')
                                       : value;
}

bool header_name_equal(const char * begin, std::size_t size, const char * expected)
{
    const std::size_t expected_size = std::strlen(expected);
    if(size != expected_size) return false;
    for(std::size_t i = 0; i < size; ++i) {
        if(lower_ascii(begin[i]) != expected[i]) return false;
    }
    return true;
}

bool parse_content_length(const char * begin, const char * end,
                          std::uint64_t & result)
{
    while(begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    if(begin == end) return false;
    std::uint64_t value = 0;
    bool have_digit = false;
    while(begin < end && *begin >= '0' && *begin <= '9') {
        const std::uint64_t digit = static_cast<std::uint64_t>(*begin - '0');
        if(value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
            return false;
        value = value * 10 + digit;
        have_digit = true;
        ++begin;
    }
    while(begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    if(!have_digit || begin != end) return false;
    result = value;
    return true;
}

bool parse_response_headers(HttpClient & client)
{
    char * header_end = nullptr;
    for(std::size_t i = 0; i + 3 < client.buffer_size; ++i) {
        if(client.buffer[i] == '\r' && client.buffer[i + 1] == '\n' &&
           client.buffer[i + 2] == '\r' && client.buffer[i + 3] == '\n') {
            header_end = client.buffer + i;
            break;
        }
    }
    if(header_end == nullptr) return false;
    client.buffer[client.buffer_size] = '\0';

    int status = 0;
    if(std::sscanf(client.buffer, "HTTP/%*s %d", &status) != 1 || status != 200)
        return false;

    client.content_remaining = kUnknownContentLength;
    client.chunked = false;
    bool has_content_length = false;
    char * line = client.buffer;
    char * const headers_end = header_end;
    while(line < headers_end) {
        char * next = std::strstr(line, "\r\n");
        if(next == nullptr || next > headers_end) next = headers_end;
        char * colon = static_cast<char *>(std::memchr(line, ':', static_cast<std::size_t>(next - line)));
        if(colon == nullptr && line != client.buffer) return false;
        if(colon != nullptr) {
            char * name_end = colon;
            while(name_end > line && (name_end[-1] == ' ' || name_end[-1] == '\t'))
                --name_end;
            char * value = colon + 1;
            while(value < next && (*value == ' ' || *value == '\t')) ++value;
            const std::size_t name_size = static_cast<std::size_t>(name_end - line);
            if(header_name_equal(line, name_size, "content-length")) {
                if(has_content_length ||
                   !parse_content_length(value, next, client.content_remaining))
                    return false;
                has_content_length = true;
            }
            else if(header_name_equal(line, name_size, "transfer-encoding")) {
                /* Basalt currently uses Content-Length. Reject chunked input
                 * rather than accidentally parsing chunk metadata as JSON. */
                client.chunked = true;
            }
        }
        if(next == headers_end) break;
        line = next + 2;
    }
    if(client.chunked) return false;

    client.body_offset = static_cast<std::size_t>(header_end - client.buffer) + 4;
    client.pending_offset = client.body_offset;
    client.headers_complete = true;
    return true;
}

bool read_response_headers(HttpClient & client)
{
    for(;;) {
        if(http_cancelled(client)) return false;
        for(std::size_t i = 0; i + 3 < client.buffer_size; ++i) {
            if(client.buffer[i] == '\r' && client.buffer[i + 1] == '\n' &&
               client.buffer[i + 2] == '\r' && client.buffer[i + 3] == '\n') {
                return parse_response_headers(client);
            }
        }
        if(client.buffer_size + 1 >= sizeof(client.buffer)) return false;
        if(!wait_for_fd(client.fd, POLLIN, client.deadline_ms, client.cancel)) return false;
        const ssize_t result = recv(client.fd, client.buffer + client.buffer_size,
                                    sizeof(client.buffer) - client.buffer_size - 1, 0);
        if(result > 0) {
            client.buffer_size += static_cast<std::size_t>(result);
            continue;
        }
        if(result < 0 && errno == EINTR) continue;
        if(result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
}

#elif defined(_WIN32)

bool widen_text(const char * input, wchar_t * output, std::size_t capacity)
{
    const int result = MultiByteToWideChar(CP_UTF8, 0, input, -1,
                                           output, static_cast<int>(capacity));
    return result > 0 && static_cast<std::size_t>(result) <= capacity;
}

bool set_winhttp_timeouts(HINTERNET handle, const HttpClient & client)
{
    const int timeout = remaining_timeout(client);
    return timeout > 0 &&
           WinHttpSetTimeouts(handle, timeout, timeout, timeout, timeout) != FALSE;
}

bool set_winhttp_receive_timeout(HINTERNET handle, const HttpClient & client)
{
    const int timeout = remaining_timeout(client);
    if(timeout <= 0) return false;
    const DWORD receive_timeout = static_cast<DWORD>(timeout);
    return WinHttpSetOption(handle, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT,
                            &receive_timeout, sizeof(receive_timeout)) != FALSE;
}

#endif /* platform-specific helpers */

} /* namespace */

std::uint64_t radar_monotonic_ms()
{
#ifdef ESP_PLATFORM
    return static_cast<std::uint64_t>(esp_timer_get_time() / 1000);
#else
    using Clock = std::chrono::steady_clock;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now().time_since_epoch()).count());
#endif
}

void radar_sleep_ms(std::uint32_t milliseconds)
{
#ifdef ESP_PLATFORM
    if(milliseconds != 0) vTaskDelay(pdMS_TO_TICKS(milliseconds));
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
#endif
}

bool http_open(HttpClient & client, const HttpConfig & config,
               const char * path, const char * accept,
               std::uint64_t cycle_deadline_ms)
{
    if(config.host == nullptr || config.host[0] == '\0' || path == nullptr ||
       config.port == 0 || config.timeout_ms == 0 || http_cancelled(client)) return false;

    const std::uint64_t now = radar_monotonic_ms();
    const std::uint64_t request_deadline = deadline_after(now, config.timeout_ms);
    client.deadline_ms = cycle_deadline_ms == 0
                             ? request_deadline
                             : std::min(request_deadline, cycle_deadline_ms);
    if(client.deadline_ms <= now) return false;
#ifdef ESP_PLATFORM
    esp_http_client_config_t http_config = {};
    http_config.host = config.host;
    http_config.port = config.port;
    http_config.path = path;
    http_config.method = HTTP_METHOD_GET;
    http_config.transport_type = HTTP_TRANSPORT_OVER_TCP;
    http_config.timeout_ms = remaining_timeout(client);
    if(http_config.timeout_ms <= 0) return false;
    http_config.disable_auto_redirect = true;
    http_config.buffer_size = 1024;
    http_config.buffer_size_tx = 512;
    http_config.keep_alive_enable = false;

    client.handle = esp_http_client_init(&http_config);
    if(client.handle == nullptr) return false;
    if(accept != nullptr &&
       esp_http_client_set_header(client.handle, "Accept", accept) != ESP_OK) {
        http_close(client);
        return false;
    }
    if(http_cancelled(client) || esp_http_client_open(client.handle, 0) != ESP_OK) {
        http_close(client);
        return false;
    }
    const int header_timeout = remaining_timeout(client);
    if(header_timeout <= 0 ||
       esp_http_client_set_timeout_ms(client.handle, header_timeout) != ESP_OK ||
       esp_http_client_fetch_headers(client.handle) < 0 ||
       esp_http_client_get_status_code(client.handle) != 200 ||
       http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) {
        http_close(client);
        return false;
    }
    return true;
#elif defined(_WIN32)
    wchar_t host[256]{};
    wchar_t request_path[256]{};
    if(!widen_text(config.host, host, 256) || !widen_text(path, request_path, 256))
        return false;
    client.session = WinHttpOpen(L"Radar360/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if(client.session == nullptr) return false;
    if(!set_winhttp_timeouts(client.session, client) ||
       !set_winhttp_receive_timeout(client.session, client)) {
        http_close(client);
        return false;
    }
    HINTERNET connection = WinHttpConnect(client.session, host, config.port);
    if(connection == nullptr) {
        http_close(client);
        return false;
    }
    if(http_cancelled(client)) {
        WinHttpCloseHandle(connection);
        http_close(client);
        return false;
    }
    client.request = WinHttpOpenRequest(connection, L"GET", request_path, nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    WinHttpCloseHandle(connection);
    if(client.request == nullptr ||
       !set_winhttp_timeouts(client.request, client) ||
       !set_winhttp_receive_timeout(client.request, client)) {
        http_close(client);
        return false;
    }
    char accept_text[160]{};
    wchar_t accept_header[160]{};
    if(accept != nullptr) {
        const int length = std::snprintf(accept_text, sizeof(accept_text),
                                         "Accept: %s\r\n", accept);
        if(length <= 0 || static_cast<std::size_t>(length) >= sizeof(accept_text) ||
           !widen_text(accept_text, accept_header, 160) ||
           !WinHttpAddRequestHeaders(client.request, accept_header, -1,
                                     WINHTTP_ADDREQ_FLAG_ADD)) {
            http_close(client);
            return false;
        }
    }
    if(http_cancelled(client) ||
       !WinHttpSendRequest(client.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        http_close(client);
        return false;
    }
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if(!set_winhttp_timeouts(client.request, client) ||
       !set_winhttp_receive_timeout(client.request, client) ||
       !WinHttpReceiveResponse(client.request, nullptr) ||
       !WinHttpQueryHeaders(client.request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) || status != 200 ||
       http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) {
        http_close(client);
        return false;
    }
    return true;
#else
    client.fd = -1;
    client.headers_complete = false;
    client.chunked = false;
    client.content_remaining = 0;
    client.buffer_size = 0;
    client.body_offset = 0;
    client.pending_offset = 0;

    char service[16]{};
    std::snprintf(service, sizeof(service), "%u",
                  static_cast<unsigned int>(config.port));
    addrinfo * addresses = resolve_addresses(config.host, service, client.deadline_ms,
                                              client.cancel);
    if(addresses == nullptr) return false;
    if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) {
        freeaddrinfo(addresses);
        return false;
    }

    int connected_fd = -1;
    for(addrinfo * address = addresses; address != nullptr; address = address->ai_next) {
        const int fd = socket(address->ai_family, address->ai_socktype,
                              address->ai_protocol);
        if(fd < 0 || !set_nonblocking(fd) || !suppress_sigpipe(fd)) {
            if(fd >= 0) close(fd);
            continue;
        }
        if(connect_nonblocking(fd, address->ai_addr, address->ai_addrlen,
                               client.deadline_ms, client.cancel)) {
            connected_fd = fd;
            break;
        }
        close(fd);
    }
    freeaddrinfo(addresses);
    if(connected_fd < 0) return false;
    client.fd = connected_fd;

    char request[1024]{};
    const int request_size = std::snprintf(
        request, sizeof(request),
        "GET %s HTTP/1.1\r\nHost: %s:%u\r\nAccept: %s\r\nConnection: close\r\n\r\n",
        path, config.host, static_cast<unsigned int>(config.port),
        accept != nullptr ? accept : "application/json");
    if(request_size <= 0 || static_cast<std::size_t>(request_size) >= sizeof(request) ||
       !send_all(client.fd, request, static_cast<std::size_t>(request_size),
                 client.deadline_ms, client.cancel) ||
       !read_response_headers(client)) {
        http_close(client);
        return false;
    }
    if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) {
        http_close(client);
        return false;
    }
    return true;
#endif
}

int http_read(HttpClient & client, char * buffer, std::size_t size)
{
    if(size == 0) return 0;
    size = std::min(size, static_cast<std::size_t>(INT_MAX));
    if(http_cancelled(client)) return -1;
#ifdef ESP_PLATFORM
    if(client.handle == nullptr || buffer == nullptr) return -1;
    const int timeout = remaining_timeout(client);
    if(timeout <= 0 || esp_http_client_set_timeout_ms(client.handle, timeout) != ESP_OK)
        return -1;
    const int requested = size > static_cast<std::size_t>(INT_MAX)
                              ? INT_MAX
                              : static_cast<int>(size);
    const int result = esp_http_client_read(client.handle, buffer, requested);
    if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
    return result;
#elif defined(_WIN32)
    if(client.request == nullptr || buffer == nullptr) return -1;
    if(!set_winhttp_timeouts(client.request, client) ||
       !set_winhttp_receive_timeout(client.request, client)) return -1;
    const DWORD requested = static_cast<DWORD>(size);
    DWORD received = 0;
    if(!WinHttpReadData(client.request, buffer, requested, &received)) return -1;
    if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
    return received == 0 ? 0 : static_cast<int>(received);
#else
    if(client.fd < 0 || buffer == nullptr || !client.headers_complete) return -1;
    if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
    if(client.content_remaining == 0) return 0;

    if(client.pending_offset < client.buffer_size) {
        std::size_t amount = std::min(size, client.buffer_size - client.pending_offset);
        if(client.content_remaining != kUnknownContentLength) {
            const std::uint64_t limited = std::min<std::uint64_t>(
                client.content_remaining, static_cast<std::uint64_t>(size));
            amount = std::min(amount, static_cast<std::size_t>(limited));
        }
        if(amount == 0) return 0;
        std::memcpy(buffer, client.buffer + client.pending_offset, amount);
        client.pending_offset += amount;
        if(client.content_remaining != kUnknownContentLength)
            client.content_remaining -= amount;
        if(client.content_remaining == 0) client.pending_offset = client.buffer_size;
        if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
        return static_cast<int>(amount);
    }

    client.buffer_size = 0;
    client.body_offset = 0;
    client.pending_offset = 0;
    std::size_t requested = size;
    if(client.content_remaining != kUnknownContentLength) {
        if(client.content_remaining == 0) return 0;
        const std::uint64_t limited = std::min<std::uint64_t>(
            client.content_remaining, static_cast<std::uint64_t>(requested));
        requested = static_cast<std::size_t>(limited);
    }
    for(;;) {
        if(!wait_for_fd(client.fd, POLLIN, client.deadline_ms, client.cancel)) return -1;
        const ssize_t result = recv(client.fd, buffer, requested, 0);
        if(result > 0) {
            if(client.content_remaining != kUnknownContentLength)
                client.content_remaining -= static_cast<std::uint64_t>(result);
            if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
            return static_cast<int>(result);
        }
        if(result == 0 && client.content_remaining == kUnknownContentLength) {
            if(http_cancelled(client) || radar_monotonic_ms() >= client.deadline_ms) return -1;
            return 0;
        }
        if(result < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        return -1;
    }
#endif
}

void http_close(HttpClient & client)
{
#ifdef ESP_PLATFORM
    if(client.handle != nullptr) {
        esp_http_client_close(client.handle);
        esp_http_client_cleanup(client.handle);
        client.handle = nullptr;
    }
#elif defined(_WIN32)
    if(client.request != nullptr) {
        WinHttpCloseHandle(client.request);
        client.request = nullptr;
    }
    if(client.session != nullptr) {
        WinHttpCloseHandle(client.session);
        client.session = nullptr;
    }
#else
    if(client.fd >= 0) close(client.fd);
    client.fd = -1;
    client.headers_complete = false;
#endif
}

} /* namespace winter */
