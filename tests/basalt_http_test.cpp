#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "basalt_http.h"

namespace {

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

void send_text(int fd, const char * text)
{
    const std::size_t size = std::strlen(text);
    std::size_t sent = 0;
    while(sent < size) {
#ifdef MSG_NOSIGNAL
        const ssize_t result = send(fd, text + sent, size - sent, MSG_NOSIGNAL);
#else
        const ssize_t result = send(fd, text + sent, size - sent, 0);
#endif
        if(result <= 0) return;
        sent += static_cast<std::size_t>(result);
    }
}

class TestServer {
public:
    explicit TestServer(const char * response, bool delay_after_response)
        : response_(response), delay_after_response_(delay_after_response)
    {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if(fd_ < 0) throw std::runtime_error("could not create test socket");
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if(bind(fd_, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
           listen(fd_, 1) != 0) {
            close(fd_);
            fd_ = -1;
            throw std::runtime_error("could not bind test socket");
        }
        socklen_t address_size = sizeof(address);
        if(getsockname(fd_, reinterpret_cast<sockaddr *>(&address), &address_size) != 0) {
            close(fd_);
            fd_ = -1;
            throw std::runtime_error("could not inspect test socket");
        }
        port_ = ntohs(address.sin_port);
        thread_ = std::thread([this]() { run(); });
    }

    ~TestServer()
    {
        if(fd_ >= 0) {
            shutdown(fd_, SHUT_RDWR);
            close(fd_);
        }
        if(thread_.joinable()) thread_.join();
    }

    std::uint16_t port() const { return port_; }

private:
    void run()
    {
        const int client = accept(fd_, nullptr, nullptr);
        if(client < 0) return;
        char request[1024]{};
        (void)recv(client, request, sizeof(request), 0);
        send_text(client, response_);
        if(delay_after_response_)
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        close(client);
    }

    int fd_ = -1;
    std::uint16_t port_ = 0;
    const char * response_;
    bool delay_after_response_;
    std::thread thread_;
};

void test_body_deadline()
{
    TestServer server("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nx", true);
    winter::HttpConfig config{"localhost", server.port(), 100};
    winter::HttpClient client;
    expect(winter::http_open(client, config, "/slots", "application/json"),
           "loopback HTTP headers were not accepted");
    char buffer[8]{};
    expect(winter::http_read(client, buffer, sizeof(buffer)) == 1 && buffer[0] == 'x',
           "available response body byte was not read");
    const std::uint64_t started = winter::radar_monotonic_ms();
    expect(winter::http_read(client, buffer, sizeof(buffer)) < 0,
           "body read outlived its absolute deadline");
    const std::uint64_t elapsed = winter::radar_monotonic_ms() - started;
    expect(elapsed < 250, "body deadline was restarted by a later read");
    winter::http_close(client);
}

void test_cycle_header_deadline()
{
    TestServer server("HTTP/1.1 200 OK\r\nContent-Le", true);
    winter::HttpConfig config{"127.0.0.1", server.port(), 1000};
    winter::HttpClient client;
    const std::uint64_t started = winter::radar_monotonic_ms();
    const std::uint64_t cycle_deadline = started + 100;
    expect(!winter::http_open(client, config, "/slots", "application/json", cycle_deadline),
           "incomplete headers were accepted");
    const std::uint64_t elapsed = winter::radar_monotonic_ms() - started;
    expect(elapsed < 250, "cycle deadline did not bound header reception");
    winter::http_close(client);
}

void test_cancellation()
{
    TestServer server("HTTP/1.1 200 OK\r\nContent-Le", true);
    winter::HttpConfig config{"127.0.0.1", server.port(), 1000};
    winter::HttpClient client;
    std::atomic<bool> cancel{false};
    client.cancel = &cancel;
    std::thread canceller([&cancel]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        cancel.store(true);
    });
    const std::uint64_t started = winter::radar_monotonic_ms();
    expect(!winter::http_open(client, config, "/slots", "application/json"),
           "cancelled request was accepted");
    const std::uint64_t elapsed = winter::radar_monotonic_ms() - started;
    canceller.join();
    expect(elapsed < 250, "cancellation did not interrupt the header wait");
    winter::http_close(client);
}

} /* namespace */

int main()
{
    std::signal(SIGPIPE, SIG_IGN);
    try {
        test_body_deadline();
        test_cycle_header_deadline();
        test_cancellation();
        std::cout << "Basalt HTTP tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << "Basalt HTTP test failed: " << error.what() << '\n';
        return 1;
    }
}
