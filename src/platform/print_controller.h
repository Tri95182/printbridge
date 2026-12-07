/*
 * SPDX-License-Identifier: MIT
 *
 * PrintController owns everything that talks to the outside world:
 *   - a poll thread that refreshes printer/queue/setup status every few seconds,
 *   - a worker thread that runs print/cancel/setup jobs so the UI never blocks,
 *   - the LAN web server (see web_server.h).
 * All public methods are thread-safe. The UI reads state through snapshot().
 */

#pragma once

#include "cups_client.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pb {

class WebServer;

struct BridgeConfig {
    std::string queue{"Canon_L100"};
    std::string printer_description{"Canon FAXPHONE L100 via CardputerZero"};
    std::string usb_vendor_id{"04a9"};  // Canon
    std::vector<std::string> model_keywords{"L100", "L170", "L150"};
    std::vector<std::string> preferred_ppds{"CNRCUPSL170ZK.ppd", "CNRCUPSL170ZS.ppd"};
    std::vector<std::string> extra_ppd_dirs;  // searched before the standard CUPS dirs
    uint16_t web_port{8631};
    std::string data_dir;          // defaults to $XDG_CACHE_HOME/printbridge or ~/.cache/printbridge
    bool start_web_server{true};
    int poll_interval_ms{2500};
};

struct SetupStatus {
    bool cups_installed{false};
    UsbPrinter usb;
    std::string ppd;            // installed driver PPD (empty = driver missing)
    std::string driver_upload;  // uploaded driver package waiting to be installed
    bool queue_exists{false};
    bool shared{false};
    bool complete() const { return cups_installed && !ppd.empty() && queue_exists && shared; }
};

struct BridgeEvent {
    uint64_t seq{0};
    bool error{false};
    std::string text;
};

struct Snapshot {
    uint64_t version{0};
    QueueStatus queue;
    SetupStatus setup;
    bool setup_running{false};
    std::vector<std::string> setup_log;
    BridgeEvent last_event;
    std::string ip;          // best LAN IPv4, empty when offline
    uint16_t web_port{0};
    bool web_running{false};
    std::string web_error;
    std::string pin;         // web login PIN shown on the device screen
};

struct PrintOptions {
    int copies{1};
    bool fit_to_page{true};
    std::string page_ranges;
    std::string title;
};

class PrintController {
public:
    explicit PrintController(BridgeConfig config = {});
    ~PrintController();

    PrintController(const PrintController&) = delete;
    PrintController& operator=(const PrintController&) = delete;

    void start();
    void stop();

    Snapshot snapshot() const;
    const BridgeConfig& config() const { return config_; }
    std::string spool_dir() const;
    std::string driver_dir() const;

    // Blocking calls (used by the web server thread).
    CommandOutcome print_file_now(const std::string& path, const PrintOptions& options,
                                  bool delete_after);
    CommandOutcome print_text_now(const std::string& text, const PrintOptions& options);
    CommandOutcome cancel_now(int job_id);

    // Fire-and-forget calls (used by the UI). Results arrive as events in the snapshot.
    void print_file_async(const std::string& path, const PrintOptions& options);
    void print_text_async(const std::string& text, const PrintOptions& options);
    void print_test_page_async();
    void cancel_async(int job_id);
    void run_setup_async(std::string password);

    void driver_uploaded(const std::string& path);
    void request_refresh();
    void post_event(const std::string& text, bool error);

private:
    void poll_loop();
    void worker_loop();
    void enqueue(std::function<void()> task);
    void refresh_status();
    void run_setup(const std::string& password);
    void setup_log(const std::string& line);
    bool install_driver(const std::string& password, const std::string& package);
    std::string new_spool_path(const std::string& prefix, const std::string& extension) const;
    void bump_version_locked();

    BridgeConfig config_;
    mutable std::mutex mutex_;
    Snapshot snapshot_;
    uint64_t event_seq_{0};

    std::atomic<bool> running_{false};
    std::atomic<bool> worker_busy_{false};
    std::thread poll_thread_;
    std::thread worker_thread_;
    std::mutex poll_mutex_;
    std::condition_variable poll_cv_;
    bool refresh_requested_{false};

    std::mutex work_mutex_;
    std::condition_variable work_cv_;
    std::deque<std::function<void()>> work_;

    std::unique_ptr<WebServer> web_;
};

// Generates a random numeric PIN of the given length.
std::string generate_pin(size_t digits);
// Best LAN IPv4 address (wlan0, then eth0, then any non-loopback), empty if none.
std::string primary_ipv4();

} // namespace pb
