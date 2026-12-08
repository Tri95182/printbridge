/*
 * SPDX-License-Identifier: MIT
 */

#include "cups_client.h"

#include "process.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace pb {
namespace {

std::string trim(std::string value) {
    const auto not_space = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    return lower(haystack).find(lower(needle)) != std::string::npos;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

std::vector<std::string> split_ws(const std::string& line) {
    std::vector<std::string> tokens;
    std::istringstream stream(line);
    std::string token;
    while (stream >> token) {
        tokens.push_back(token);
    }
    return tokens;
}

bool all_digits(const std::string& value) {
    return !value.empty() &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); });
}

std::string read_small_file(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) {
        return {};
    }
    std::string value;
    std::getline(file, value);
    return trim(value);
}

std::string first_meaningful_line(const std::string& output) {
    for (const auto& line : split_lines(output)) {
        const auto t = trim(line);
        if (!t.empty()) {
            return t;
        }
    }
    return {};
}

} // namespace

const char* printer_state_name(PrinterState state) {
    switch (state) {
        case PrinterState::NoCups:
            return "CUPS missing";
        case PrinterState::NotConfigured:
            return "Not set up";
        case PrinterState::Idle:
            return "Ready";
        case PrinterState::Printing:
            return "Printing";
        case PrinterState::Stopped:
            return "Paused";
        case PrinterState::Unknown:
        default:
            return "Unknown";
    }
}

// lpq output:
//   Canon_L100 is ready and printing
//   Rank    Owner   Job     File(s)                         Total Size
//   active  pi      12      report.pdf                      10240 bytes
//   1st     anonymous 13    My Photo.jpg                    1024 bytes
std::vector<PrintJob> parse_lpq(const std::string& output) {
    std::vector<PrintJob> jobs;
    bool in_table = false;
    for (const auto& raw : split_lines(output)) {
        const auto line = trim(raw);
        if (line.empty()) {
            continue;
        }
        if (!in_table) {
            if (line.rfind("Rank", 0) == 0 && contains_ci(line, "owner")) {
                in_table = true;
            }
            continue;
        }
        auto tokens = split_ws(line);
        // rank owner job <title words...> <size> bytes
        if (tokens.size() < 5 || tokens.back() != "bytes" || !all_digits(tokens[2])) {
            continue;
        }
        PrintJob job;
        job.rank = tokens[0];
        job.owner = tokens[1];
        job.id = std::stoi(tokens[2]);
        const auto& size_token = tokens[tokens.size() - 2];
        job.size_bytes = all_digits(size_token) ? std::stoll(size_token) : 0;
        std::string title;
        for (size_t i = 3; i + 2 < tokens.size(); ++i) {
            if (!title.empty()) {
                title += ' ';
            }
            title += tokens[i];
        }
        job.title = title.empty() ? "(untitled)" : title;
        jobs.push_back(job);
    }
    return jobs;
}

// lpstat -p Q:
//   printer Canon_L100 is idle.  enabled since Fri 04 Dec 2026 ...
//   printer Canon_L100 now printing Canon_L100-12.  enabled since ...
//   printer Canon_L100 disabled since ... -
//   \tPaused
//   \tWaiting for printer to become available.
//   lpstat: Invalid destination name in list "Canon_L100".
bool parse_lpstat_printer(const std::string& output, QueueStatus& status) {
    const auto lines = split_lines(output);
    bool found = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto line = trim(lines[i]);
        if (line.rfind("printer ", 0) != 0) {
            continue;
        }
        found = true;
        if (line.find(" disabled ") != std::string::npos ||
            line.find(" disabled since") != std::string::npos) {
            status.state = PrinterState::Stopped;
        }
        else if (line.find(" now printing ") != std::string::npos) {
            status.state = PrinterState::Printing;
        }
        else if (line.find(" is idle") != std::string::npos) {
            status.state = PrinterState::Idle;
        }
        else {
            status.state = PrinterState::Unknown;
        }
        // Following indented lines carry the reason / state message.
        for (size_t j = i + 1; j < lines.size(); ++j) {
            if (lines[j].empty() || !(lines[j][0] == '\t' || lines[j][0] == ' ')) {
                break;
            }
            const auto reason = trim(lines[j]);
            if (!reason.empty() && reason != "-") {
                status.reason = reason;
                break;
            }
        }
        break;
    }
    return found;
}

int parse_lp_job_id(const std::string& output) {
    const std::string marker = "request id is ";
    const auto pos = output.find(marker);
    if (pos == std::string::npos) {
        return 0;
    }
    auto end = output.find_first_of(" \n(", pos + marker.size());
    const auto id_text = output.substr(pos + marker.size(), end == std::string::npos ? std::string::npos
                                                                                       : end - pos - marker.size());
    const auto dash = id_text.rfind('-');
    if (dash == std::string::npos) {
        return 0;
    }
    const auto digits = id_text.substr(dash + 1);
    return all_digits(digits) ? std::stoi(digits) : 0;
}

bool parse_lpoptions_shared(const std::string& output) {
    return output.find("printer-is-shared=true") != std::string::npos ||
           output.find("printer-is-shared=1") != std::string::npos;
}

namespace {

// Model part of a usb:// URI, URL-decoded: "usb://Canon/L100%20FAX?serial=1" -> "L100 FAX".
std::string usb_uri_model(const std::string& uri) {
    const std::string prefix = "usb://";
    auto start = uri.find('/', prefix.size());
    if (start == std::string::npos) {
        return {};
    }
    ++start;
    const auto end = uri.find('?', start);
    const auto raw = uri.substr(start, end == std::string::npos ? std::string::npos : end - start);
    std::string model;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            model.push_back(static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        }
        else {
            model.push_back(raw[i]);
        }
    }
    return model;
}

// Canon fax/printer combos expose a separate fax interface whose model ends in "FAX"
// (e.g. "L100/L150/L170 FAX"). Printing to it does nothing, so never pick it.
bool is_fax_interface(const std::string& uri) {
    const auto model = lower(trim(usb_uri_model(uri)));
    return model == "fax" || (model.size() > 4 && model.compare(model.size() - 4, 4, " fax") == 0);
}

} // namespace

// lpinfo -v lines look like:
//   direct usb://Canon/L100/L150/L170%20FAX?serial=01692001F203      (fax side: skip)
//   direct usb://Canon/L100/L150/L170?serial=01692001F203&interface=1 (printer side)
//   direct cnusbufr2:/dev/usb/lp0                                     (Canon backend: ignored)
std::string pick_usb_uri(const std::string& lpinfo_output,
                         const std::vector<std::string>& model_keywords) {
    std::string fallback;
    for (const auto& raw : split_lines(lpinfo_output)) {
        const auto tokens = split_ws(raw);
        if (tokens.size() < 2) {
            continue;
        }
        const auto& uri = tokens[1];
        if (uri.rfind("usb://", 0) != 0 || !contains_ci(uri, "canon") || is_fax_interface(uri)) {
            continue;
        }
        for (const auto& keyword : model_keywords) {
            if (contains_ci(usb_uri_model(uri), keyword)) {
                return uri;
            }
        }
        if (fallback.empty()) {
            fallback = uri;
        }
    }
    return fallback;
}

bool valid_page_ranges(const std::string& ranges) {
    if (ranges.empty() || ranges.size() > 64) {
        return ranges.empty();
    }
    // segment := N | N-M | N- ; segments separated by commas
    size_t i = 0;
    while (i < ranges.size()) {
        size_t start_digits = 0;
        while (i < ranges.size() && std::isdigit(static_cast<unsigned char>(ranges[i]))) {
            ++i;
            ++start_digits;
        }
        if (start_digits == 0) {
            return false;
        }
        if (i < ranges.size() && ranges[i] == '-') {
            ++i;
            while (i < ranges.size() && std::isdigit(static_cast<unsigned char>(ranges[i]))) {
                ++i;
            }
        }
        if (i < ranges.size()) {
            if (ranges[i] != ',' || i + 1 == ranges.size()) {
                return false;
            }
            ++i;
        }
    }
    return true;
}

bool cups_tools_available() {
    return program_exists("lp") && program_exists("lpstat");
}

QueueStatus query_queue(const std::string& queue) {
    QueueStatus status;
    if (!cups_tools_available()) {
        status.state = PrinterState::NoCups;
        return status;
    }

    const auto lpstat = run_process({"lpstat", "-p", queue}, {}, 8000);
    if (!parse_lpstat_printer(lpstat.output, status)) {
        status.state = PrinterState::NotConfigured;
        if (lpstat.output.find("Unable to connect") != std::string::npos ||
            lpstat.output.find("scheduler is not running") != std::string::npos) {
            status.state = PrinterState::Unknown;
            status.reason = "CUPS service is not running";
        }
        return status;
    }

    const auto accepting = run_process({"lpstat", "-a", queue}, {}, 8000);
    status.accepting = accepting.output.find("not accepting") == std::string::npos;

    const auto options = run_process({"lpoptions", "-p", queue}, {}, 8000);
    status.shared = parse_lpoptions_shared(options.output);

    const auto lpq = run_process({"lpq", "-P", queue}, {}, 8000);
    status.jobs = parse_lpq(lpq.output);
    if (status.state == PrinterState::Idle && !status.jobs.empty() &&
        status.jobs.front().rank == "active") {
        status.state = PrinterState::Printing;
    }
    return status;
}

CommandOutcome submit_print(const PrintRequest& request) {
    CommandOutcome outcome;
    if (!cups_tools_available()) {
        outcome.message = "CUPS is not installed";
        return outcome;
    }
    if (request.file.empty() || request.file[0] != '/') {
        outcome.message = "File path must be absolute";
        return outcome;
    }
    if (!valid_page_ranges(request.page_ranges)) {
        outcome.message = "Bad page range";
        return outcome;
    }

    std::vector<std::string> argv = {"lp", "-d", request.queue};
    const int copies = std::clamp(request.copies, 1, 99);
    argv.push_back("-n");
    argv.push_back(std::to_string(copies));
    if (!request.title.empty()) {
        argv.push_back("-t");
        argv.push_back(request.title);
    }
    if (request.fit_to_page && !request.plain_text) {
        argv.push_back("-o");
        argv.push_back("fit-to-page");
    }
    if (!request.page_ranges.empty()) {
        argv.push_back("-P");
        argv.push_back(request.page_ranges);
    }
    if (request.plain_text) {
        argv.push_back("-o");
        argv.push_back("cpi=12");
        argv.push_back("-o");
        argv.push_back("lpi=7");
        argv.push_back("-o");
        argv.push_back("page-left=54");
        argv.push_back("-o");
        argv.push_back("page-top=54");
    }
    argv.push_back("--");
    argv.push_back(request.file);

    const auto result = run_process(argv, {}, 120000);
    outcome.job_id = parse_lp_job_id(result.output);
    outcome.ok = result.exit_code == 0 && outcome.job_id > 0;
    if (outcome.ok) {
        outcome.message = "Sent as job " + std::to_string(outcome.job_id);
    }
    else {
        const auto line = first_meaningful_line(result.output);
        outcome.message = line.empty() ? "lp failed" : line;
    }
    return outcome;
}

CommandOutcome cancel_job(const std::string& queue, int job_id) {
    CommandOutcome outcome;
    if (job_id <= 0) {
        outcome.message = "No job selected";
        return outcome;
    }
    const auto result = run_process({"cancel", queue + "-" + std::to_string(job_id)}, {}, 10000);
    outcome.ok = result.exit_code == 0;
    outcome.job_id = job_id;
    if (outcome.ok) {
        outcome.message = "Cancelled job " + std::to_string(job_id);
    }
    else {
        const auto line = first_meaningful_line(result.output);
        if (line.find("Forbidden") != std::string::npos || line.find("not-authorized") != std::string::npos ||
            line.find("Not authorized") != std::string::npos) {
            outcome.message = "Job belongs to another user";
        }
        else {
            outcome.message = line.empty() ? "cancel failed" : line;
        }
    }
    return outcome;
}

UsbPrinter find_usb_printer(const std::string& vendor_id_hex) {
    UsbPrinter printer;
    std::error_code ec;
    // PB_TEST_USB_ROOT lets host-side tests point at a fake sysfs tree.
    const char* test_root = std::getenv("PB_TEST_USB_ROOT");
    const std::filesystem::path root(test_root && test_root[0] ? test_root : "/sys/bus/usb/devices");
    if (!std::filesystem::is_directory(root, ec)) {
        return printer;
    }
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        const auto vendor = lower(read_small_file(entry.path() / "idVendor"));
        if (vendor != lower(vendor_id_hex)) {
            continue;
        }
        // Must expose a printer-class interface (bInterfaceClass 07) somewhere below.
        bool is_printer = false;
        for (const auto& sub : std::filesystem::directory_iterator(entry.path(), ec)) {
            if (read_small_file(sub.path() / "bInterfaceClass") == "07") {
                is_printer = true;
                break;
            }
        }
        if (!is_printer) {
            continue;
        }
        printer.found = true;
        printer.manufacturer = read_small_file(entry.path() / "manufacturer");
        printer.product = read_small_file(entry.path() / "product");
        printer.serial = read_small_file(entry.path() / "serial");
        break;
    }
    return printer;
}

std::string find_installed_ppd(const std::vector<std::string>& preferred_names,
                               const std::vector<std::string>& keywords,
                               const std::vector<std::string>& extra_dirs) {
    std::vector<std::filesystem::path> dirs(extra_dirs.begin(), extra_dirs.end());
    dirs.insert(dirs.end(), {
        "/usr/share/cups/model",
        "/usr/share/ppd",
        "/usr/local/share/cups/model",
        "/opt/cups/model",
    });
    std::error_code ec;
    std::string keyword_match;
    for (const auto& dir : dirs) {
        if (!std::filesystem::is_directory(dir, ec)) {
            continue;
        }
        auto it = std::filesystem::recursive_directory_iterator(
            dir, std::filesystem::directory_options::skip_permission_denied, ec);
        for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 3) {
                it.disable_recursion_pending();
            }
            if (!it->is_regular_file(ec)) {
                continue;
            }
            const auto name = it->path().filename().string();
            const auto lname = lower(name);
            if (lname.find(".ppd") == std::string::npos) {
                continue;
            }
            for (const auto& preferred : preferred_names) {
                if (lname == lower(preferred) || lname == lower(preferred) + ".gz") {
                    return std::filesystem::absolute(it->path()).lexically_normal().string();
                }
            }
            if (keyword_match.empty() && lname.rfind("cnr", 0) == 0) {
                for (const auto& keyword : keywords) {
                    if (lname.find(lower(keyword)) != std::string::npos) {
                        keyword_match = std::filesystem::absolute(it->path()).lexically_normal().string();
                        break;
                    }
                }
            }
        }
        ec.clear();
    }
    return keyword_match;
}

} // namespace pb
