/*
 * SPDX-License-Identifier: MIT
 *
 * Small HTTP/1.1 server (one thread per connection, max 4) for the LAN print page.
 *  - Only answers clients with private / link-local / loopback IPv4 addresses.
 *  - Login with the 6-digit PIN shown on the device; session cookie afterwards.
 *  - POSTs require the X-PB header, which a cross-site form cannot send (CSRF guard).
 *  - Uploads are streamed to disk, never held fully in memory.
 */

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pb {

class PrintController;

struct HttpRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers;  // lower-case keys
    long long content_length{-1};
    std::string client_ip;
};

// Exposed for unit tests.
std::string url_decode(const std::string& value);
std::map<std::string, std::string> parse_query(const std::string& query);
std::string json_escape(const std::string& value);
std::string sanitize_filename(const std::string& name);
bool is_lan_ipv4(uint32_t host_order_address);
bool allowed_print_extension(const std::string& filename);

class WebServer {
public:
    WebServer(PrintController& controller, uint16_t port, std::string pin);
    ~WebServer();

    WebServer(const WebServer&) = delete;
    WebServer& operator=(const WebServer&) = delete;

    bool start(std::string& error);
    void stop();
    bool running() const { return running_; }

private:
    void accept_loop();
    void handle_client(int fd, const std::string& client_ip);

    bool authorized(const HttpRequest& request);
    void route(int fd, HttpRequest& request, std::string& leftover);

    void handle_login(int fd, HttpRequest& request, std::string& leftover);
    void handle_status(int fd);
    void handle_print(int fd, HttpRequest& request, std::string& leftover);
    void handle_text(int fd, HttpRequest& request, std::string& leftover);
    void handle_cancel(int fd, HttpRequest& request);
    void handle_driver(int fd, HttpRequest& request, std::string& leftover);
    void handle_default(int fd, HttpRequest& request);
    void handle_driver_list(int fd, HttpRequest& request);
    void handle_driver_choice(int fd, HttpRequest& request);

    bool read_body(int fd, HttpRequest& request, std::string& leftover, size_t max, std::string& body);
    bool stream_body_to_file(int fd, HttpRequest& request, std::string& leftover, size_t max,
                             const std::string& path, std::string& error);

    PrintController& controller_;
    uint16_t port_;
    std::string pin_;
    int listen_fd_{-1};
    std::atomic<bool> running_{false};
    std::atomic<int> active_{0};
    std::thread thread_;

    std::mutex session_mutex_;
    std::vector<std::string> sessions_;
    int failed_logins_{0};
    std::chrono::steady_clock::time_point lockout_until_{};
};

} // namespace pb
