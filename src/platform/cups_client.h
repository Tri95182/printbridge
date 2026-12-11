/*
 * SPDX-License-Identifier: MIT
 *
 * Thin wrapper around the CUPS command-line tools (lp, lpq, lpstat, lpoptions, cancel,
 * lpinfo, lpadmin, cupsctl). Using the CLI keeps the app free of a libcups build
 * dependency and lets it run as a normal user. Parsers and the driver ranking are pure
 * functions so they can be unit-tested on a desktop.
 *
 * Printer support is brand-neutral: printers are found on USB (sysfs, no root), and a
 * driver is chosen by matching the printer's IEEE 1284 device ID against every driver
 * CUPS knows about (`lpinfo -l -m`), the same way desktop "Add printer" dialogs do.
 */

#pragma once

#include <string>
#include <vector>

namespace pb {

enum class PrinterState {
    Unknown,
    NoCups,        // CUPS client tools are not installed
    NotConfigured, // queue does not exist
    Idle,
    Printing,
    Stopped,       // queue disabled / paused
};

const char* printer_state_name(PrinterState state);

struct PrintJob {
    int id{0};
    std::string queue;  // filled by the controller when merging queues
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

// A CUPS queue as reported by `lpstat -v`.
struct QueueInfo {
    std::string name;
    std::string uri;
};

// A printer seen on USB through sysfs (no root needed).
struct UsbPrinter {
    std::string key;           // stable id: "vvvv:pppp:serial" (serial may be empty)
    std::string vendor_id;     // hex, lower case
    std::string product_id;
    std::string manufacturer;  // USB strings, may be empty
    std::string product;
    std::string serial;
    std::string device_id;     // IEEE 1284 ID from the usblp driver, may be empty
    std::string make() const;  // best manufacturer name (device ID MFG, else USB string)
    std::string model() const; // best model name (device ID MDL, else USB product)
    std::string display_name() const;
};

// A device from `lpinfo -l -v` (needs root, used during setup).
struct CupsDevice {
    std::string uri;
    std::string device_class;  // "direct", "network", ...
    std::string info;
    std::string make_and_model;
    std::string device_id;
};

// A driver from `lpinfo -l -m`.
struct DriverModel {
    std::string name;            // value for `lpadmin -m`
    std::string make_and_model;
    std::string device_id;
};

struct DriverCandidate {
    std::string name;
    std::string label;
    int score{0};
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
// `lpstat -v` -> queues; `lpstat -d` -> default queue name (empty if none).
std::vector<QueueInfo> parse_lpstat_devices(const std::string& output);
std::string parse_lpstat_default(const std::string& output);
// `lpinfo -l -v` and `lpinfo -l -m`.
std::vector<CupsDevice> parse_lpinfo_devices(const std::string& output);
std::vector<DriverModel> parse_lpinfo_models(const std::string& output);
// IEEE 1284 device ID field, e.g. ("MFG:Brother;MDL:HL-2240;", "MDL") -> "HL-2240".
// Accepts the long names too (MANUFACTURER, MODEL, COMMAND SET).
std::string device_id_field(const std::string& device_id, const std::string& key);
// Validates "1-3,5,7-" style page ranges.
bool valid_page_ranges(const std::string& ranges);

// ---- USB URI helpers (pure) ----
// Model part of a usb:// URI, URL-decoded: "usb://Canon/L100%20FAX?serial=1" -> "L100 FAX".
std::string usb_uri_model(const std::string& uri);
std::string usb_uri_serial(const std::string& uri);
// Canon fax/printer combos expose a separate fax interface whose model ends in "FAX".
bool is_fax_interface(const std::string& uri);
// Picks the printing URI for a USB printer from `lpinfo -l -v` devices: same serial
// (or same model when there is no serial), never a fax interface.
std::string pick_device_uri(const std::vector<CupsDevice>& devices, const UsbPrinter& printer);
// True if a queue URI points at this USB printer.
bool uri_matches_printer(const std::string& uri, const UsbPrinter& printer);

// ---- driver matching (pure) ----
// Ranks drivers for a printer, best first. Only plausible matches are returned
// (same make with a matching model number), plus generic PostScript / PCL drivers when
// the printer's command set says it speaks them.
std::vector<DriverCandidate> rank_drivers(const std::vector<DriverModel>& models,
                                          const std::string& make,
                                          const std::string& model,
                                          const std::string& device_id,
                                          size_t limit = 40);
// Queue name for a new printer, unique among existing queues: "Brother_HL-2240_series".
std::string make_queue_name(const std::string& make, const std::string& model,
                            const std::vector<std::string>& existing);
// Hint shown when no driver matches, based on the USB vendor id.
std::string driver_hint_for_vendor(const std::string& vendor_id);

// ---- live queries (run CLI tools) ----
bool cups_tools_available();
std::vector<QueueInfo> list_queues();
std::string default_queue();
QueueStatus query_queue(const std::string& queue);
CommandOutcome submit_print(const PrintRequest& request);
CommandOutcome cancel_job(int job_id);
CommandOutcome set_user_default(const std::string& queue);
// `lpinfo -l -m` (all installed drivers). Slow on large driver sets; cache the result.
std::vector<DriverModel> list_installed_drivers();

// Scans /sys/bus/usb/devices for printers (USB interface class 7).
std::vector<UsbPrinter> find_usb_printers();

} // namespace pb
