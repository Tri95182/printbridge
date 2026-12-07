/*
 * SPDX-License-Identifier: MIT
 *
 * Thin wrapper around the CUPS command-line tools (lp, lpq, lpstat, lpoptions, cancel,
 * lpinfo, lpadmin, cupsctl). Using the CLI keeps the app free of a libcups build
 * dependency and lets it run as a normal user. Parsers are separate pure functions so
 * they can be unit-tested on a desktop.
 */

#pragma once

#include <string>
#include <vector>

namespace pb {

enum class PrinterState {
    Unknown,
    NoCups,        // CUPS client tools are not installed
    NotConfigured, // queue does not exist yet
    Idle,
    Printing,
    Stopped,       // queue disabled / paused
};

const char* printer_state_name(PrinterState state);

struct PrintJob {
    int id{0};
    std::string rank;   // "active", "1st", ...
    std::string owner;
    std::string title;
    long long size_bytes{0};
};

struct QueueStatus {
    PrinterState state{PrinterState::Unknown};
    std::string reason;          // extra line from lpstat -p, e.g. "Waiting for printer..."
    bool accepting{true};
    bool shared{false};
    std::vector<PrintJob> jobs;
};

struct UsbPrinter {
    bool found{false};
    std::string manufacturer;
    std::string product;
    std::string serial;
};

struct PrintRequest {
    std::string queue;
    std::string file;         // absolute path
    std::string title;
    int copies{1};
    bool fit_to_page{true};
    std::string page_ranges;  // "1-3,5" or empty for all
    bool plain_text{false};   // apply text layout options
};

struct CommandOutcome {
    bool ok{false};
    int job_id{0};
    std::string message;
};

// ---- parsers (pure) ----
std::vector<PrintJob> parse_lpq(const std::string& output);
// Parses `lpstat -p <queue>`: fills state and reason. Returns false if queue unknown.
bool parse_lpstat_printer(const std::string& output, QueueStatus& status);
// Parses "request id is Q-12 (1 file(s))" -> 12. Returns 0 when absent.
int parse_lp_job_id(const std::string& output);
// True when `lpoptions -p Q` output has printer-is-shared=true.
bool parse_lpoptions_shared(const std::string& output);
// Picks the best usb:// URI for a Canon printer from `lpinfo -v` output.
std::string pick_usb_uri(const std::string& lpinfo_output,
                         const std::vector<std::string>& model_keywords);
// Validates "1-3,5,7-" style page ranges.
bool valid_page_ranges(const std::string& ranges);

// ---- live queries (run CLI tools) ----
bool cups_tools_available();
QueueStatus query_queue(const std::string& queue);
CommandOutcome submit_print(const PrintRequest& request);
CommandOutcome cancel_job(const std::string& queue, int job_id);

// Scans /sys/bus/usb/devices for a printer from the given USB vendor id (hex, e.g. "04a9").
UsbPrinter find_usb_printer(const std::string& vendor_id_hex);

// Finds an installed PPD for the printer. Looks for preferred file names first, then any
// PPD whose name contains one of the keywords. Returns an absolute path or empty.
std::string find_installed_ppd(const std::vector<std::string>& preferred_names,
                               const std::vector<std::string>& keywords,
                               const std::vector<std::string>& extra_dirs = {});

} // namespace pb
