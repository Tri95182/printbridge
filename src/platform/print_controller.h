/*
 * SPDX-License-Identifier: MIT
 *
 * PrintController owns everything that talks to the outside world:
 *   - a poll thread that refreshes printers, queues and USB devices every few seconds,
 *   - a worker thread that runs print/cancel/setup jobs so the UI never blocks,
 *   - the LAN web server (see web_server.h).
 * It manages any number of printers. Each USB printer gets its own CUPS queue, shared on
 * the network, with a driver picked automatically (or chosen on the web page).
 * All public methods are thread-safe. The UI reads state through snapshot().
 */

#pragma once

#include "cups_client.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pb {

class WebServer;

struct BridgeConfig {
    uint16_t web_port{8631};
    std::string data_dir;    // defaults to $XDG_CACHE_HOME/printbridge or ~/.cache/printbridge
    std::string config_dir;  // defaults to $XDG_CONFIG_HOME/printbridge or ~/.config/printbridge
    std::string location{"CardputerZero"};
    bool start_web_server{true};
    int poll_interval_ms{2500};
};

// A CUPS queue on this device.
struct PrinterStatus {
    std::string queue;
    std::string uri;
    QueueStatus status;
    bool is_default{false};
    bool usb{false};        // queue prints to a USB printer
    bool connected{true};   // USB printer currently plugged in (always true for non-USB)
    std::string display_name() const;
};

// A printer seen on USB, and what setup knows about it.
struct DetectedPrinter {
    UsbPrinter usb;
    std::string queue;         // CUPS queue for it, empty if not set up yet
    std::string chosen_driver; // driver picked on the web page (applied by Setup)
    std::string chosen_label;
    bool choice_pending{false};// chosen driver not applied yet
};

struct SetupStatus {
    bool cups_installed{false};
    std::vector<DetectedPrinter> detected;
    std::string driver_upload;  // uploaded driver package waiting to be installed
    bool all_shared{false};     // every USB queue is shared
    int pending() const;        // printers without a queue, or with a new driver choice
    bool complete() const;
};

struct BridgeEvent {
    uint64_t seq{0};
    bool error{false};
    std::string text;
};

struct Snapshot {
    uint64_t version{0};
    std::vector<PrinterStatus> printers;
    std::string default_queue;
    std::vector<PrintJob> jobs;  // all queues, each job tagged with its queue
    SetupStatus setup;
    bool setup_running{false};
    std::vector<std::string> setup_log;
    BridgeEvent last_event;
    std::string ip;          // best LAN IPv4, empty when offline
    uint16_t web_port{0};
    bool web_running{false};
    std::string web_error;
    std::string pin;         // web login PIN shown on the device screen

    const PrinterStatus* find(const std::string& queue) const;
    // The queue to print to: `requested` if it exists, else the default, else the first.
    std::string target_queue(const std::string& requested = {}) const;
};

struct PrintOptions {
    std::string queue;  // empty = default printer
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
    CommandOutcome set_default_now(const std::string& queue);
    // Drivers that fit a detected printer, best first (runs `lpinfo -l -m` once, cached).
    std::vector<DriverCandidate> driver_candidates(const std::string& printer_key);
    // Remembers a driver for a printer; Setup applies it. Empty model clears the choice.
    CommandOutcome choose_driver(const std::string& printer_key, const std::string& model);

    // Fire-and-forget calls (used by the UI). Results arrive as events in the snapshot.
    void print_file_async(const std::string& path, const PrintOptions& options);
    void print_text_async(const std::string& text, const PrintOptions& options);
    void print_test_page_async(const std::string& queue);
    void cancel_async(int job_id);
    void set_default_async(const std::string& queue);
    void run_setup_async(std::string password);

    void driver_uploaded(const std::string& path);
    void request_refresh();
    void post_event(const std::string& text, bool error);

private:
    struct DriverChoice {
        std::string model;
        std::string label;
        std::string applied;  // model last applied by Setup
    };

    void poll_loop();
    void worker_loop();
    void enqueue(std::function<void()> task);
    void refresh_status();
    void run_setup(const std::string& password);
    void setup_log(const std::string& line);
    bool install_driver(const std::string& password, const std::string& package);
    std::string new_spool_path(const std::string& prefix, const std::string& extension) const;
    void bump_version_locked();
    std::vector<DriverModel> installed_drivers();
    void invalidate_drivers();
    void load_choices();
    void save_choices_locked() const;
    std::string choices_path() const;

    BridgeConfig config_;
    mutable std::mutex mutex_;
    Snapshot snapshot_;
    uint64_t event_seq_{0};
    std::map<std::string, DriverChoice> choices_;  // by UsbPrinter::key, guarded by mutex_

    std::mutex drivers_mutex_;
    std::vector<DriverModel> drivers_;
    bool drivers_loaded_{false};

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
