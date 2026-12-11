/*
 * SPDX-License-Identifier: MIT
 */

#include "web_server.h"

#include "print_controller.h"
#include "web_ui.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <poll.h>
#include <random>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace pb {
namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxHeaderBytes = 16 * 1024;
constexpr size_t kMaxJsonBody = 64 * 1024;
constexpr size_t kMaxPrintUpload = 60ULL * 1024 * 1024;
constexpr size_t kMaxDriverUpload = 150ULL * 1024 * 1024;
constexpr size_t kMaxNoteBytes = 32 * 1024;
constexpr size_t kMaxSessions = 16;
constexpr int kSocketTimeoutSeconds = 30;
constexpr int kMaxConnections = 4;

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string trim(const std::string& value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0  // macOS: SIGPIPE is ignored process-wide in WebServer::start
#endif

bool send_all(int fd, const char* data, size_t size) {
    while (size > 0) {
        const ssize_t n = send(fd, data, size, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        data += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

const char* status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 411: return "Length Required";
        case 413: return "Payload Too Large";
        case 415: return "Unsupported Media Type";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        default: return "OK";
    }
}

void send_response(int fd, int code, const std::string& content_type, const std::string& body,
                   const std::string& extra_headers = {}) {
    std::ostringstream head;
    head << "HTTP/1.1 " << code << ' ' << status_text(code) << "\r\n"
         << "Content-Type: " << content_type << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "Cache-Control: no-store\r\n"
         << "X-Content-Type-Options: nosniff\r\n"
         << "X-Frame-Options: DENY\r\n"
         << "Referrer-Policy: no-referrer\r\n"
         << "Connection: close\r\n"
         << extra_headers << "\r\n";
    const auto header = head.str();
    if (send_all(fd, header.data(), header.size())) {
        send_all(fd, body.data(), body.size());
    }
}

void send_json(int fd, int code, const std::string& json, const std::string& extra_headers = {}) {
    send_response(fd, code, "application/json; charset=utf-8", json, extra_headers);
}

void send_error(int fd, int code, const std::string& message) {
    send_json(fd, code, "{\"ok\":false,\"error\":\"" + json_escape(message) + "\"}");
}

std::string random_token() {
    std::random_device device;
    std::uniform_int_distribution<int> byte(0, 255);
    static const char* hex = "0123456789abcdef";
    std::string token;
    for (int i = 0; i < 24; ++i) {
        const int b = byte(device);
        token.push_back(hex[b >> 4]);
        token.push_back(hex[b & 15]);
    }
    return token;
}

bool constant_time_equal(const std::string& a, const std::string& b) {
    unsigned char diff = static_cast<unsigned char>(a.size() ^ b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ (i < b.size() ? b[i] : 0));
    }
    return diff == 0;
}

std::string cookie_value(const HttpRequest& request, const std::string& name) {
    const auto it = request.headers.find("cookie");
    if (it == request.headers.end()) {
        return {};
    }
    std::istringstream stream(it->second);
    std::string part;
    while (std::getline(stream, part, ';')) {
        part = trim(part);
        const auto eq = part.find('=');
        if (eq != std::string::npos && part.substr(0, eq) == name) {
            return part.substr(eq + 1);
        }
    }
    return {};
}

int query_int(const HttpRequest& request, const std::string& key, int fallback) {
    const auto it = request.query.find(key);
    if (it == request.query.end() || it->second.empty() || it->second.size() > 6) {
        return fallback;
    }
    if (!std::all_of(it->second.begin(), it->second.end(), [](unsigned char c) { return std::isdigit(c); })) {
        return fallback;
    }
    return std::stoi(it->second);
}

std::string query_str(const HttpRequest& request, const std::string& key) {
    const auto it = request.query.find(key);
    return it == request.query.end() ? std::string() : it->second;
}

PrintOptions options_from_query(const HttpRequest& request) {
    PrintOptions options;
    options.copies = std::clamp(query_int(request, "copies", 1), 1, 99);
    options.fit_to_page = query_str(request, "fit") != "0";
    options.page_ranges = query_str(request, "pages");
    options.queue = query_str(request, "printer");
    return options;
}

} // namespace

std::string url_decode(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (c == '+') {
            out.push_back(' ');
        }
        else if (c == '%' && i + 2 < value.size() && std::isxdigit(static_cast<unsigned char>(value[i + 1])) &&
                 std::isxdigit(static_cast<unsigned char>(value[i + 2]))) {
            out.push_back(static_cast<char>(std::stoi(value.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        }
        else {
            out.push_back(c);
        }
    }
    return out;
}

std::map<std::string, std::string> parse_query(const std::string& query) {
    std::map<std::string, std::string> result;
    std::istringstream stream(query);
    std::string pair;
    while (std::getline(stream, pair, '&')) {
        if (pair.empty()) {
            continue;
        }
        const auto eq = pair.find('=');
        const auto key = url_decode(pair.substr(0, eq));
        const auto value = eq == std::string::npos ? std::string() : url_decode(pair.substr(eq + 1));
        result[key] = value;
    }
    return result;
}

std::string json_escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (const unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '<': out += "\\u003c"; break;
            case '>': out += "\\u003e"; break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                }
                else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string sanitize_filename(const std::string& name) {
    // Keep only the last path component, then a conservative character set.
    auto base = name;
    const auto slash = base.find_last_of("/\\");
    if (slash != std::string::npos) {
        base = base.substr(slash + 1);
    }
    std::string out;
    for (const unsigned char c : base) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_' || c == ' ') {
            out.push_back(static_cast<char>(c));
        }
        else if (c >= 0x80) {
            continue;  // drop non-ASCII bytes
        }
        else {
            out.push_back('_');
        }
    }
    while (!out.empty() && (out.front() == '.' || out.front() == ' ' || out.front() == '-')) {
        out.erase(out.begin());
    }
    if (out.size() > 80) {
        const auto dot = out.rfind('.');
        const auto ext = (dot != std::string::npos && out.size() - dot <= 6) ? out.substr(dot) : std::string();
        out = out.substr(0, 80 - ext.size()) + ext;
    }
    return out.empty() ? "upload" : out;
}

bool is_lan_ipv4(uint32_t a) {
    const auto in = [a](uint32_t net, int bits) {
        const uint32_t mask = bits == 0 ? 0 : (~0U << (32 - bits));
        return (a & mask) == (net & mask);
    };
    return in(0x7F000000, 8) ||   // 127/8
           in(0x0A000000, 8) ||   // 10/8
           in(0xAC100000, 12) ||  // 172.16/12
           in(0xC0A80000, 16) ||  // 192.168/16
           in(0xA9FE0000, 16) ||  // 169.254/16
           in(0x64400000, 10);    // 100.64/10 (CGNAT, e.g. Tailscale)
}

bool allowed_print_extension(const std::string& filename) {
    const auto ext = lower(fs::path(filename).extension().string());
    static const char* allowed[] = {".pdf", ".ps", ".txt", ".jpg", ".jpeg", ".png",
                                    ".gif", ".tif", ".tiff", ".bmp", ".pwg", ".urf"};
    return std::any_of(std::begin(allowed), std::end(allowed), [&](const char* a) { return ext == a; });
}

WebServer::WebServer(PrintController& controller, uint16_t port, std::string pin)
    : controller_(controller), port_(port), pin_(std::move(pin)) {}

WebServer::~WebServer() {
    stop();
}

bool WebServer::start(std::string& error) {
    signal(SIGPIPE, SIG_IGN);
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        error = std::string("socket: ") + std::strerror(errno);
        return false;
    }
    fcntl(listen_fd_, F_SETFD, FD_CLOEXEC);
    int one = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        error = "port " + std::to_string(port_) + " busy: " + std::strerror(errno);
        close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    if (listen(listen_fd_, 8) != 0) {
        error = std::string("listen: ") + std::strerror(errno);
        close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread([this] { accept_loop(); });
    return true;
}

void WebServer::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (listen_fd_ >= 0) {
        shutdown(listen_fd_, SHUT_RDWR);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    // Let in-flight requests finish (each socket has a 30 s timeout).
    for (int i = 0; i < 400 && active_ > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        listen_fd_ = -1;
    }
}

void WebServer::accept_loop() {
    while (running_) {
        pollfd pfd{listen_fd_, POLLIN, 0};
        const int ready = poll(&pfd, 1, 500);
        if (ready <= 0) {
            continue;
        }
        sockaddr_in client {};
        socklen_t len = sizeof(client);
        const int fd = accept(listen_fd_, reinterpret_cast<sockaddr*>(&client), &len);
        if (fd < 0) {
            continue;
        }
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        timeval tv{kSocketTimeoutSeconds, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &client.sin_addr, ip, sizeof(ip));
        if (!is_lan_ipv4(ntohl(client.sin_addr.s_addr))) {
            send_error(fd, 403, "LAN clients only");
            shutdown(fd, SHUT_RDWR);
            close(fd);
            continue;
        }
        if (active_ >= kMaxConnections) {
            send_error(fd, 429, "Busy, try again");
            shutdown(fd, SHUT_RDWR);
            close(fd);
            continue;
        }
        ++active_;
        std::thread([this, fd, client_ip = std::string(ip)] {
            handle_client(fd, client_ip);
            shutdown(fd, SHUT_RDWR);
            close(fd);
            --active_;
        }).detach();
    }
}

void WebServer::handle_client(int fd, const std::string& client_ip) {
    std::string buffer;
    char chunk[4096];
    size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        const ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            return;
        }
        buffer.append(chunk, static_cast<size_t>(n));
        // A TLS ClientHello starts with 0x16. Browsers that try HTTPS first (Chrome's
        // HTTPS-Upgrades) would otherwise wait for the socket timeout before falling
        // back to http://. Close at once so they fall back immediately.
        if (static_cast<unsigned char>(buffer[0]) == 0x16) {
            return;
        }
        header_end = buffer.find("\r\n\r\n");
        if (header_end == std::string::npos && buffer.size() > kMaxHeaderBytes) {
            send_error(fd, 400, "Header too large");
            return;
        }
    }

    HttpRequest request;
    request.client_ip = client_ip;
    std::istringstream head(buffer.substr(0, header_end));
    std::string line;
    if (!std::getline(head, line)) {
        return;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    std::istringstream request_line(line);
    std::string target;
    std::string version;
    request_line >> request.method >> target >> version;
    if (request.method.empty() || target.empty() || target[0] != '/') {
        send_error(fd, 400, "Bad request line");
        return;
    }
    const auto q = target.find('?');
    request.path = target.substr(0, q);
    if (q != std::string::npos) {
        request.query = parse_query(target.substr(q + 1));
    }
    while (std::getline(head, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        request.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    const auto cl = request.headers.find("content-length");
    if (cl != request.headers.end()) {
        const auto& v = cl->second;
        if (!v.empty() && v.size() < 15 &&
            std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); })) {
            request.content_length = std::stoll(v);
        }
        else {
            send_error(fd, 400, "Bad Content-Length");
            return;
        }
    }
    if (request.headers.count("transfer-encoding")) {
        send_error(fd, 411, "Chunked uploads not supported");
        return;
    }

    std::string leftover = buffer.substr(header_end + 4);
    route(fd, request, leftover);
}

bool WebServer::authorized(const HttpRequest& request) {
    const auto token = cookie_value(request, "pb_session");
    if (token.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(session_mutex_);
    return std::any_of(sessions_.begin(), sessions_.end(),
                       [&](const std::string& s) { return constant_time_equal(s, token); });
}

void WebServer::route(int fd, HttpRequest& request, std::string& leftover) {
    if (request.method == "GET" && (request.path == "/" || request.path == "/index.html")) {
        send_response(fd, 200, "text/html; charset=utf-8", web_ui_html(),
                      "Content-Security-Policy: default-src 'self'; style-src 'unsafe-inline'; "
                      "script-src 'unsafe-inline'; img-src 'self' data:\r\n");
        return;
    }
    if (request.method == "GET" && request.path == "/favicon.ico") {
        send_response(fd, 404, "text/plain", "");
        return;
    }

    if (request.method == "POST") {
        // CSRF guard: browsers will not send a custom header cross-origin without CORS.
        if (request.headers.find("x-pb") == request.headers.end()) {
            send_error(fd, 403, "Missing X-PB header");
            return;
        }
        if (request.path == "/api/login") {
            handle_login(fd, request, leftover);
            return;
        }
    }

    if (request.path.rfind("/api/", 0) != 0) {
        send_error(fd, 404, "Not found");
        return;
    }
    if (!authorized(request)) {
        send_error(fd, 401, "Login required");
        return;
    }

    if (request.method == "GET" && request.path == "/api/status") {
        handle_status(fd);
    }
    else if (request.method == "POST" && request.path == "/api/print") {
        handle_print(fd, request, leftover);
    }
    else if (request.method == "POST" && request.path == "/api/text") {
        handle_text(fd, request, leftover);
    }
    else if (request.method == "POST" && request.path == "/api/cancel") {
        handle_cancel(fd, request);
    }
    else if (request.method == "POST" && request.path == "/api/driver") {
        handle_driver(fd, request, leftover);
    }
    else if (request.method == "POST" && request.path == "/api/default") {
        handle_default(fd, request);
    }
    else if (request.method == "GET" && request.path == "/api/drivers") {
        handle_driver_list(fd, request);
    }
    else if (request.method == "POST" && request.path == "/api/driver-choice") {
        handle_driver_choice(fd, request);
    }
    else if (request.method == "POST" && request.path == "/api/logout") {
        const auto token = cookie_value(request, "pb_session");
        {
            std::lock_guard<std::mutex> lock(session_mutex_);
            sessions_.erase(std::remove(sessions_.begin(), sessions_.end(), token), sessions_.end());
        }
        send_json(fd, 200, "{\"ok\":true}", "Set-Cookie: pb_session=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict\r\n");
    }
    else {
        send_error(fd, 404, "Not found");
    }
}

bool WebServer::read_body(int fd, HttpRequest& request, std::string& leftover, size_t max, std::string& body) {
    if (request.content_length < 0) {
        send_error(fd, 411, "Content-Length required");
        return false;
    }
    if (static_cast<size_t>(request.content_length) > max) {
        send_error(fd, 413, "Body too large");
        return false;
    }
    body = std::move(leftover);
    char chunk[4096];
    while (body.size() < static_cast<size_t>(request.content_length)) {
        const ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            return false;
        }
        body.append(chunk, static_cast<size_t>(n));
    }
    body.resize(static_cast<size_t>(request.content_length));
    return true;
}

bool WebServer::stream_body_to_file(int fd, HttpRequest& request, std::string& leftover, size_t max,
                                    const std::string& path, std::string& error) {
    if (request.content_length <= 0) {
        error = "Empty upload";
        return false;
    }
    if (static_cast<size_t>(request.content_length) > max) {
        error = "File too large (max " + std::to_string(max / (1024 * 1024)) + " MB)";
        return false;
    }
    const int out = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0) {
        error = std::string("Cannot save upload: ") + std::strerror(errno);
        return false;
    }
    size_t remaining = static_cast<size_t>(request.content_length);
    bool ok = true;
    const auto write_all = [&](const char* data, size_t size) {
        while (size > 0) {
            const ssize_t n = write(out, data, size);
            if (n < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            data += n;
            size -= static_cast<size_t>(n);
        }
        return true;
    };
    const size_t first = std::min(remaining, leftover.size());
    if (first > 0) {
        ok = write_all(leftover.data(), first);
        remaining -= first;
    }
    leftover.clear();
    std::vector<char> chunk(64 * 1024);
    while (ok && remaining > 0) {
        const ssize_t n = recv(fd, chunk.data(), std::min(chunk.size(), remaining), 0);
        if (n <= 0) {
            ok = false;
            error = "Upload interrupted";
            break;
        }
        ok = write_all(chunk.data(), static_cast<size_t>(n));
        if (!ok) {
            error = "Disk full?";
        }
        remaining -= static_cast<size_t>(n);
    }
    close(out);
    if (!ok) {
        std::error_code ec;
        fs::remove(path, ec);
    }
    return ok;
}

void WebServer::handle_login(int fd, HttpRequest& request, std::string& leftover) {
    {
        std::lock_guard<std::mutex> lock(session_mutex_);
        if (std::chrono::steady_clock::now() < lockout_until_) {
            send_error(fd, 429, "Too many attempts. Wait a minute.");
            return;
        }
    }
    std::string body;
    if (!read_body(fd, request, leftover, kMaxJsonBody, body)) {
        return;
    }
    const auto form = parse_query(body);
    const auto it = form.find("pin");
    const std::string pin = it == form.end() ? std::string() : trim(it->second);

    std::lock_guard<std::mutex> lock(session_mutex_);
    if (!constant_time_equal(pin, pin_)) {
        if (++failed_logins_ >= 5) {
            failed_logins_ = 0;
            lockout_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        }
        send_error(fd, 401, "Wrong PIN");
        return;
    }
    failed_logins_ = 0;
    auto token = random_token();
    sessions_.push_back(token);
    if (sessions_.size() > kMaxSessions) {
        sessions_.erase(sessions_.begin());
    }
    send_json(fd, 200, "{\"ok\":true}",
              "Set-Cookie: pb_session=" + token + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2592000\r\n");
}

void WebServer::handle_status(int fd) {
    const auto snap = controller_.snapshot();
    const auto& s = snap.setup;
    const auto b = [](bool v) { return v ? "true" : "false"; };
    std::ostringstream json;
    json << "{\"ok\":true"
         << ",\"ip\":\"" << json_escape(snap.ip) << "\""
         << ",\"default\":\"" << json_escape(snap.target_queue()) << "\""
         << ",\"printers\":[";
    for (size_t i = 0; i < snap.printers.size(); ++i) {
        const auto& p = snap.printers[i];
        json << (i ? "," : "") << "{\"queue\":\"" << json_escape(p.queue) << "\""
             << ",\"name\":\"" << json_escape(p.display_name()) << "\""
             << ",\"state\":\"" << json_escape(printer_state_name(p.status.state)) << "\""
             << ",\"reason\":\"" << json_escape(p.status.reason) << "\""
             << ",\"shared\":" << b(p.status.shared) << ",\"connected\":" << b(p.connected)
             << ",\"usb\":" << b(p.usb) << ",\"default\":" << b(p.is_default)
             << ",\"jobs\":" << p.status.jobs.size() << "}";
    }
    json << "],\"setup\":{\"cups\":" << b(s.cups_installed) << ",\"shared\":" << b(s.all_shared)
         << ",\"running\":" << b(snap.setup_running) << ",\"complete\":" << b(s.complete())
         << ",\"pending\":" << s.pending()
         << ",\"driver_upload\":\"" << json_escape(fs::path(s.driver_upload).filename().string()) << "\""
         << ",\"detected\":[";
    for (size_t i = 0; i < s.detected.size(); ++i) {
        const auto& d = s.detected[i];
        json << (i ? "," : "") << "{\"key\":\"" << json_escape(d.usb.key) << "\""
             << ",\"name\":\"" << json_escape(d.usb.display_name()) << "\""
             << ",\"queue\":\"" << json_escape(d.queue) << "\""
             << ",\"driver\":\"" << json_escape(d.chosen_label) << "\""
             << ",\"pending\":" << b(d.queue.empty() || d.choice_pending)
             << ",\"hint\":\"" << json_escape(driver_hint_for_vendor(d.usb.vendor_id)) << "\"}";
    }
    json << "]},\"event\":{\"seq\":" << snap.last_event.seq << ",\"error\":" << b(snap.last_event.error)
         << ",\"text\":\"" << json_escape(snap.last_event.text) << "\"},\"jobs\":[";
    for (size_t i = 0; i < snap.jobs.size(); ++i) {
        const auto& j = snap.jobs[i];
        json << (i ? "," : "") << "{\"id\":" << j.id << ",\"queue\":\"" << json_escape(j.queue)
             << "\",\"rank\":\"" << json_escape(j.rank) << "\",\"owner\":\"" << json_escape(j.owner)
             << "\",\"title\":\"" << json_escape(j.title) << "\",\"size\":" << j.size_bytes << "}";
    }
    json << "]}";
    send_json(fd, 200, json.str());
}

void WebServer::handle_default(int fd, HttpRequest& request) {
    const auto outcome = controller_.set_default_now(query_str(request, "printer"));
    if (outcome.ok) {
        send_json(fd, 200, "{\"ok\":true}");
    }
    else {
        send_error(fd, 400, outcome.message);
    }
}

void WebServer::handle_driver_list(int fd, HttpRequest& request) {
    const auto candidates = controller_.driver_candidates(query_str(request, "key"));
    std::ostringstream json;
    json << "{\"ok\":true,\"drivers\":[";
    for (size_t i = 0; i < candidates.size(); ++i) {
        json << (i ? "," : "") << "{\"name\":\"" << json_escape(candidates[i].name) << "\",\"label\":\""
             << json_escape(candidates[i].label) << "\",\"score\":" << candidates[i].score << "}";
    }
    json << "]}";
    send_json(fd, 200, json.str());
}

void WebServer::handle_driver_choice(int fd, HttpRequest& request) {
    const auto outcome = controller_.choose_driver(query_str(request, "key"), query_str(request, "model"));
    if (outcome.ok) {
        send_json(fd, 200, "{\"ok\":true,\"message\":\"" + json_escape(outcome.message) + "\"}");
    }
    else {
        send_error(fd, 400, outcome.message);
    }
}

void WebServer::handle_print(int fd, HttpRequest& request, std::string& leftover) {
    const auto name = sanitize_filename(query_str(request, "name"));
    if (!allowed_print_extension(name)) {
        send_error(fd, 415, "Unsupported file type. Use PDF, JPG, PNG, TXT or PostScript.");
        return;
    }
    auto options = options_from_query(request);
    if (!valid_page_ranges(options.page_ranges)) {
        send_error(fd, 400, "Pages must look like 1-3,5");
        return;
    }
    options.title = name;
    if (!options.queue.empty() && !controller_.snapshot().find(options.queue)) {
        send_error(fd, 400, "Unknown printer");
        return;
    }
    const auto ext = fs::path(name).extension().string();
    const auto path = (fs::path(controller_.spool_dir()) /
                       ("web-" + std::to_string(::getpid()) + "-" + std::to_string(std::random_device{}()) + lower(ext)))
                          .string();
    std::string error;
    if (!stream_body_to_file(fd, request, leftover, kMaxPrintUpload, path, error)) {
        send_error(fd, error.find("too large") != std::string::npos ? 413 : 400, error);
        return;
    }
    const auto outcome = controller_.print_file_now(path, options, true);
    if (outcome.ok) {
        send_json(fd, 200, "{\"ok\":true,\"job\":" + std::to_string(outcome.job_id) + ",\"message\":\"" +
                               json_escape(outcome.message) + "\"}");
    }
    else {
        send_error(fd, 502, outcome.message);
    }
}

void WebServer::handle_text(int fd, HttpRequest& request, std::string& leftover) {
    std::string body;
    if (!read_body(fd, request, leftover, kMaxNoteBytes, body)) {
        return;
    }
    auto options = options_from_query(request);
    options.page_ranges.clear();
    options.title = sanitize_filename(query_str(request, "title"));
    if (options.title == "upload") {
        options.title = "Note";
    }
    const auto outcome = controller_.print_text_now(body, options);
    if (outcome.ok) {
        send_json(fd, 200, "{\"ok\":true,\"job\":" + std::to_string(outcome.job_id) + "}");
    }
    else {
        send_error(fd, 502, outcome.message);
    }
}

void WebServer::handle_cancel(int fd, HttpRequest& request) {
    const int id = query_int(request, "id", 0);
    const auto outcome = controller_.cancel_now(id);
    if (outcome.ok) {
        send_json(fd, 200, "{\"ok\":true}");
    }
    else {
        send_error(fd, 502, outcome.message);
    }
}

void WebServer::handle_driver(int fd, HttpRequest& request, std::string& leftover) {
    const auto name = sanitize_filename(query_str(request, "name"));
    const auto lname = lower(name);
    const bool is_deb = lname.size() > 4 && lname.compare(lname.size() - 4, 4, ".deb") == 0;
    const bool is_tgz = (lname.size() > 7 && lname.compare(lname.size() - 7, 7, ".tar.gz") == 0) ||
                        (lname.size() > 4 && lname.compare(lname.size() - 4, 4, ".tgz") == 0);
    if (!is_deb && !is_tgz) {
        send_error(fd, 415, "Upload a Linux driver package: .deb or .tar.gz (ARM64)");
        return;
    }
    // Only one pending driver package at a time.
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(controller_.driver_dir(), ec)) {
        if (entry.is_regular_file(ec)) {
            fs::remove(entry.path(), ec);
        }
    }
    const auto path = (fs::path(controller_.driver_dir()) / name).string();
    std::string error;
    if (!stream_body_to_file(fd, request, leftover, kMaxDriverUpload, path, error)) {
        send_error(fd, error.find("too large") != std::string::npos ? 413 : 400, error);
        return;
    }
    controller_.driver_uploaded(path);
    send_json(fd, 200, "{\"ok\":true,\"message\":\"Driver saved. Run Setup on the Cardputer.\"}");
}

} // namespace pb
