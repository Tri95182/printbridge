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
#include <map>
#include <sstream>

namespace pb {
namespace fs = std::filesystem;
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

bool has_digit(const std::string& value) {
    return std::any_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); });
}

std::string read_small_file(const fs::path& path) {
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

// Lower-case letters and digits only: "HL-2240 series" -> "hl2240series".
std::string norm(const std::string& value) {
    std::string out;
    for (const unsigned char c : value) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    return out;
}

// Manufacturer names as they appear in device IDs vs. driver names.
std::string norm_make(const std::string& make) {
    auto n = norm(make);
    static const std::pair<const char*, const char*> aliases[] = {
        {"hewlettpackard", "hp"},   {"kyoceramita", "kyocera"}, {"konicaminolta", "minolta"},
        {"fujixerox", "xerox"},     {"fujifilm", "xerox"},      {"oki data", "oki"},
        {"okidata", "oki"},         {"lexmarkinternational", "lexmark"},
    };
    for (const auto& alias : aliases) {
        if (n.rfind(alias.first, 0) == 0) {
            return alias.second;
        }
    }
    return n;
}

std::string url_decode(const std::string& raw) {
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            out.push_back(static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        }
        else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

// Finds `token` in `text` (both normalized) where it is not glued to other digits:
// "hl2240" matches "brotherhl2240dseries" but "l100" does not match "l1000".
bool contains_model_token(const std::string& text, const std::string& token) {
    if (token.empty()) {
        return false;
    }
    size_t pos = 0;
    while ((pos = text.find(token, pos)) != std::string::npos) {
        const bool digit_before = pos > 0 && std::isdigit(static_cast<unsigned char>(text[pos - 1])) &&
                                  std::isdigit(static_cast<unsigned char>(token.front()));
        const size_t end = pos + token.size();
        const bool digit_after = end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])) &&
                                 std::isdigit(static_cast<unsigned char>(token.back()));
        if (!digit_before && !digit_after) {
            return true;
        }
        ++pos;
    }
    return false;
}

// Model numbers in a model string: "L100/L150/L170" -> {l100, l150, l170};
// "HL-2240 series" -> {hl2240}; "LaserJet Professional P1102" -> {p1102, laserjetprofessionalp1102}.
std::vector<std::string> model_tokens(const std::string& model) {
    std::vector<std::string> tokens;
    const auto add = [&tokens](const std::string& t) {
        if (t.size() >= 2 && has_digit(t) && std::find(tokens.begin(), tokens.end(), t) == tokens.end()) {
            tokens.push_back(t);
        }
    };
    std::string segment;
    std::istringstream parts(model);
    while (std::getline(parts, segment, '/')) {
        std::string cleaned;
        for (const auto& word : split_ws(segment)) {
            const auto lw = lower(word);
            if (lw == "series" || lw == "printer" || lw == "fax" || lw == "mfp" || lw == "mfc") {
                continue;
            }
            add(norm(word));
            cleaned += word;
        }
        add(norm(cleaned));
    }
    return tokens;
}

const std::map<std::string, std::string>& vendor_names() {
    static const std::map<std::string, std::string> names = {
        {"03f0", "HP"},     {"04a9", "Canon"},     {"04f9", "Brother"}, {"04b8", "Epson"},
        {"04e8", "Samsung"}, {"0482", "Kyocera"},  {"043d", "Lexmark"}, {"0924", "Xerox"},
        {"132b", "Konica Minolta"}, {"05ca", "Ricoh"}, {"06bc", "OKI"}, {"0a5f", "Zebra"},
        {"04da", "Panasonic"}, {"0b0b", "Dymo"},   {"0922", "Dymo"},    {"1504", "Bixolon"},
        {"0519", "Star Micronics"}, {"154f", "SNBC"}, {"0dd4", "Custom"}, {"040a", "Kodak"},
    };
    return names;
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

std::string UsbPrinter::make() const {
    auto mfg = device_id_field(device_id, "MFG");
    if (!mfg.empty()) {
        return mfg;
    }
    if (!manufacturer.empty()) {
        return manufacturer;
    }
    const auto it = vendor_names().find(vendor_id);
    return it == vendor_names().end() ? std::string("USB") : it->second;
}

std::string UsbPrinter::model() const {
    auto mdl = device_id_field(device_id, "MDL");
    return mdl.empty() ? (product.empty() ? std::string("Printer") : product) : mdl;
}

std::string UsbPrinter::display_name() const {
    const auto mk = make();
    const auto md = model();
    const auto md_norm = norm(md);
    if (md_norm.rfind(norm(mk), 0) == 0 || md_norm.rfind(norm_make(mk), 0) == 0) {
        return md;
    }
    return mk + " " + md;
}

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

// "device for Canon_L100: usb://Canon/L100?serial=1"
std::vector<QueueInfo> parse_lpstat_devices(const std::string& output) {
    std::vector<QueueInfo> queues;
    const std::string marker = "device for ";
    for (const auto& raw : split_lines(output)) {
        const auto line = trim(raw);
        if (line.rfind(marker, 0) != 0) {
            continue;
        }
        const auto colon = line.find(": ", marker.size());
        if (colon == std::string::npos) {
            continue;
        }
        queues.push_back({line.substr(marker.size(), colon - marker.size()), trim(line.substr(colon + 2))});
    }
    return queues;
}

// "system default destination: Canon_L100" / "no system default destination"
std::string parse_lpstat_default(const std::string& output) {
    const std::string marker = "system default destination: ";
    const auto pos = output.find(marker);
    if (pos == std::string::npos) {
        return {};
    }
    auto end = output.find('\n', pos);
    return trim(output.substr(pos + marker.size(), end == std::string::npos ? std::string::npos
                                                                             : end - pos - marker.size()));
}

namespace {

// Splits `lpinfo -l` output into records starting with "<Header>: key = value".
std::vector<std::map<std::string, std::string>> parse_lpinfo_records(const std::string& output,
                                                                     const std::string& header,
                                                                     const std::string& first_key) {
    std::vector<std::map<std::string, std::string>> records;
    const std::string start = header + ":";
    for (const auto& raw : split_lines(output)) {
        auto line = trim(raw);
        if (line.rfind(start, 0) == 0) {
            records.emplace_back();
            line = trim(line.substr(start.size()));
        }
        else if (records.empty()) {
            continue;
        }
        const auto eq = line.find(" = ");
        if (eq == std::string::npos) {
            const auto bare = line.find('=');
            if (bare == std::string::npos) {
                continue;
            }
            records.back()[trim(line.substr(0, bare))] = trim(line.substr(bare + 1));
            continue;
        }
        records.back()[trim(line.substr(0, eq))] = trim(line.substr(eq + 3));
    }
    records.erase(std::remove_if(records.begin(), records.end(),
                                 [&](const auto& r) { return r.find(first_key) == r.end(); }),
                  records.end());
    return records;
}

std::string get(const std::map<std::string, std::string>& record, const std::string& key) {
    const auto it = record.find(key);
    return it == record.end() ? std::string() : it->second;
}

} // namespace

std::vector<CupsDevice> parse_lpinfo_devices(const std::string& output) {
    std::vector<CupsDevice> devices;
    for (const auto& r : parse_lpinfo_records(output, "Device", "uri")) {
        devices.push_back({get(r, "uri"), get(r, "class"), get(r, "info"), get(r, "make-and-model"),
                           get(r, "device-id")});
    }
    return devices;
}

std::vector<DriverModel> parse_lpinfo_models(const std::string& output) {
    std::vector<DriverModel> models;
    for (const auto& r : parse_lpinfo_records(output, "Model", "name")) {
        models.push_back({get(r, "name"), get(r, "make-and-model"), get(r, "device-id")});
    }
    return models;
}

std::string device_id_field(const std::string& device_id, const std::string& key) {
    const auto want = lower(key);
    const auto alias = want == "mfg" ? std::string("manufacturer")
                       : want == "mdl" ? std::string("model")
                       : want == "cmd" ? std::string("command set")
                                       : want;
    std::istringstream stream(device_id);
    std::string part;
    while (std::getline(stream, part, ';')) {
        const auto colon = part.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const auto k = lower(trim(part.substr(0, colon)));
        if (k == want || k == alias) {
            return trim(part.substr(colon + 1));
        }
    }
    return {};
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


std::string usb_uri_model(const std::string& uri) {
    const std::string prefix = "usb://";
    if (uri.rfind(prefix, 0) != 0) {
        return {};
    }
    auto start = uri.find('/', prefix.size());
    if (start == std::string::npos) {
        return {};
    }
    ++start;
    const auto end = uri.find('?', start);
    return url_decode(uri.substr(start, end == std::string::npos ? std::string::npos : end - start));
}

std::string usb_uri_serial(const std::string& uri) {
    const auto q = uri.find('?');
    if (q == std::string::npos) {
        return {};
    }
    std::istringstream params(uri.substr(q + 1));
    std::string param;
    while (std::getline(params, param, '&')) {
        if (param.rfind("serial=", 0) == 0) {
            return url_decode(param.substr(7));
        }
    }
    return {};
}

bool is_fax_interface(const std::string& uri) {
    const auto model = lower(trim(usb_uri_model(uri)));
    return model == "fax" || (model.size() > 4 && model.compare(model.size() - 4, 4, " fax") == 0);
}

bool uri_matches_printer(const std::string& uri, const UsbPrinter& printer) {
    if (uri.rfind("usb://", 0) != 0) {
        return false;
    }
    const auto serial = usb_uri_serial(uri);
    if (!printer.serial.empty() && !serial.empty()) {
        return serial == printer.serial;
    }
    const auto uri_model = norm(usb_uri_model(uri));
    return !uri_model.empty() &&
           (uri_model == norm(printer.model()) || uri_model == norm(printer.product));
}

std::string pick_device_uri(const std::vector<CupsDevice>& devices, const UsbPrinter& printer) {
    std::string same_make;
    int same_make_count = 0;
    for (const auto& device : devices) {
        const auto& uri = device.uri;
        if (uri.rfind("usb://", 0) != 0 || is_fax_interface(uri)) {
            continue;
        }
        if (uri_matches_printer(uri, printer)) {
            return uri;
        }
        const auto uri_make = uri.substr(6, uri.find('/', 6) - 6);
        if (norm_make(url_decode(uri_make)) == norm_make(printer.make())) {
            same_make = uri;
            ++same_make_count;
        }
    }
    // One printer of that make and nothing matched exactly (e.g. no serial): use it.
    return same_make_count == 1 ? same_make : std::string();
}

std::vector<DriverCandidate> rank_drivers(const std::vector<DriverModel>& models,
                                          const std::string& make,
                                          const std::string& model,
                                          const std::string& device_id,
                                          size_t limit) {
    const auto mk = norm_make(make);
    const auto tokens = model_tokens(model);
    const auto model_norm = norm(model);
    // Printer languages from the device ID, e.g. "PJL,PCL,PCLXL,POSTSCRIPT".
    bool speaks_ps = false;
    bool speaks_pcl = false;
    {
        std::istringstream langs(lower(device_id_field(device_id, "CMD")));
        std::string lang;
        while (std::getline(langs, lang, ',')) {
            lang = trim(lang);
            speaks_ps = speaks_ps || lang == "ps" || lang.find("postscript") != std::string::npos ||
                        lang == "br-script" || lang == "brscript";
            speaks_pcl = speaks_pcl || lang.rfind("pcl", 0) == 0;
        }
    }

    std::vector<DriverCandidate> ranked;
    for (const auto& m : models) {
        const auto label = m.make_and_model.empty() ? m.name : m.make_and_model;
        const auto label_l = lower(label);
        const auto cand = norm(label);
        int score = 0;

        if (label_l.rfind("generic ", 0) == 0) {
            if (speaks_ps && label_l.find("postscript") != std::string::npos) {
                score = 5;
            }
            else if (speaks_pcl && label_l.find("pcl") != std::string::npos) {
                score = 4;
            }
            if (score > 0) {
                ranked.push_back({m.name, label, score});
            }
            continue;
        }

        const auto cand_make = norm_make(device_id_field(m.device_id, "MFG"));
        const bool make_ok = !mk.empty() && (cand.rfind(mk, 0) == 0 || norm_make(label).rfind(mk, 0) == 0 ||
                                             (!cand_make.empty() && cand_make == mk));
        if (!make_ok) {
            continue;
        }
        const auto cand_mdl = norm(device_id_field(m.device_id, "MDL"));
        if (!cand_mdl.empty() && cand_mdl == model_norm) {
            score += 100;
        }
        int token_score = 0;
        for (const auto& t : tokens) {
            if (contains_model_token(cand, t)) {
                token_score = 60;
            }
        }
        // Same family: same-length model number where only the last digit differs
        // (HP LaserJet 1020 vs 1022). "L100" is not in the family of "L1000".
        if (token_score == 0) {
            for (const auto& t : tokens) {
                if (t.size() < 4 || !std::isdigit(static_cast<unsigned char>(t.back()))) {
                    continue;
                }
                const auto stem = t.substr(0, t.size() - 1);
                for (size_t pos = cand.find(stem); pos != std::string::npos; pos = cand.find(stem, pos + 1)) {
                    const size_t digit = pos + stem.size();
                    const bool next_is_digit = digit < cand.size() && std::isdigit(static_cast<unsigned char>(cand[digit]));
                    const bool then_not_digit = digit + 1 >= cand.size() ||
                                                !std::isdigit(static_cast<unsigned char>(cand[digit + 1]));
                    const bool clean_start = pos == 0 || !std::isdigit(static_cast<unsigned char>(cand[pos - 1])) ||
                                             !std::isdigit(static_cast<unsigned char>(stem.front()));
                    if (next_is_digit && then_not_digit && clean_start) {
                        token_score = 20;
                        break;
                    }
                }
            }
        }
        score += token_score;
        if (score == 0) {
            continue;
        }

        // Prefer drivers known to work well; avoid fax and deprecated ones.
        if (label_l.find("recommended") != std::string::npos) score += 15;
        if (label_l.find("brlaser") != std::string::npos) score += 12;
        if (label_l.find("hpcups") != std::string::npos) score += 10;
        if (label_l.find("escpr") != std::string::npos) score += 8;
        if (speaks_ps && (label_l.find("postscript") != std::string::npos || label_l.find(" ps") != std::string::npos)) score += 8;
        if (label_l.find("ufr") != std::string::npos || label_l.find("cnrcups") != std::string::npos) score += 6;
        if (label_l.find("foo2") != std::string::npos || label_l.find("splix") != std::string::npos) score += 6;
        if (label_l.find("gutenprint") != std::string::npos) score += 4;
        if (label_l.find("expert") != std::string::npos) score -= 2;
        if (label_l.find("hpijs") != std::string::npos) score -= 5;
        if (label_l.find("deprecated") != std::string::npos) score -= 30;
        if (label_l.find("fax") != std::string::npos && model_norm.find("fax") == std::string::npos &&
            label_l.find("faxphone") == std::string::npos) {
            score -= 100;
        }
        if (score > 0) {
            ranked.push_back({m.name, label, score});
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const DriverCandidate& a, const DriverCandidate& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.label < b.label;
    });
    if (ranked.size() > limit) {
        ranked.resize(limit);
    }
    return ranked;
}

std::string make_queue_name(const std::string& make, const std::string& model,
                            const std::vector<std::string>& existing) {
    // "L100/L150/L170" lists models sharing one ID: name the queue after the first.
    std::string base = trim(model.substr(0, model.find('/')));
    if (base.empty()) {
        base = model;
    }
    if (norm(base).rfind(norm(make), 0) != 0 && norm(base).rfind(norm_make(make), 0) != 0 && !make.empty()) {
        base = make + " " + base;
    }
    std::string name;
    bool last_sep = false;
    for (const unsigned char c : base) {
        if (std::isalnum(c) || c == '-') {
            name.push_back(static_cast<char>(c));
            last_sep = false;
        }
        else if (!last_sep && !name.empty()) {
            name.push_back('_');
            last_sep = true;
        }
    }
    while (!name.empty() && name.back() == '_') {
        name.pop_back();
    }
    if (name.size() > 40) {
        name.resize(40);
    }
    if (name.empty()) {
        name = "Printer";
    }
    const auto taken = [&existing](const std::string& candidate) {
        return std::any_of(existing.begin(), existing.end(),
                           [&](const std::string& e) { return lower(e) == lower(candidate); });
    };
    if (!taken(name)) {
        return name;
    }
    for (int i = 2; i < 100; ++i) {
        const auto candidate = name + "_" + std::to_string(i);
        if (!taken(candidate)) {
            return candidate;
        }
    }
    return name + "_x";
}

std::string driver_hint_for_vendor(const std::string& vendor_id) {
    const auto v = lower(vendor_id);
    if (v == "04a9") return "Canon lasers need Canon's UFR II / LIPS driver for Linux (ARM64) from canon.com";
    if (v == "04f9") return "Install printer-driver-brlaser, or upload Brother's Linux driver";
    if (v == "03f0") return "Install printer-driver-hpcups (HPLIP) or printer-driver-foo2zjs";
    if (v == "04b8") return "Install printer-driver-escpr or printer-driver-gutenprint";
    if (v == "04e8" || v == "0924") return "Install printer-driver-splix";
    if (v == "040a") return "Install printer-driver-c2esp";
    return "Upload the maker's Linux ARM64 driver, or pick a generic driver";
}

bool cups_tools_available() {
    return program_exists("lp") && program_exists("lpstat");
}

std::vector<QueueInfo> list_queues() {
    if (!cups_tools_available()) {
        return {};
    }
    return parse_lpstat_devices(run_process({"lpstat", "-v"}, {}, 8000).output);
}

std::string default_queue() {
    if (!cups_tools_available()) {
        return {};
    }
    return parse_lpstat_default(run_process({"lpstat", "-d"}, {}, 8000).output);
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

CommandOutcome cancel_job(int job_id) {
    CommandOutcome outcome;
    if (job_id <= 0) {
        outcome.message = "No job selected";
        return outcome;
    }
    const auto result = run_process({"cancel", std::to_string(job_id)}, {}, 10000);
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

CommandOutcome set_user_default(const std::string& queue) {
    CommandOutcome outcome;
    const auto result = run_process({"lpoptions", "-d", queue}, {}, 8000);
    outcome.ok = result.exit_code == 0;
    outcome.message = outcome.ok ? "Default printer: " + queue : first_meaningful_line(result.output);
    return outcome;
}

std::vector<DriverModel> list_installed_drivers() {
    if (!program_exists("lpinfo")) {
        return {};
    }
    const auto result = run_process({"lpinfo", "-l", "-m"}, {}, 180000, 64ULL * 1024 * 1024);
    return parse_lpinfo_models(result.output);
}

std::vector<UsbPrinter> find_usb_printers() {
    std::vector<UsbPrinter> printers;
    // PB_TEST_USB_ROOT lets host-side tests point at a fake sysfs tree.
    const char* test_root = std::getenv("PB_TEST_USB_ROOT");
    const fs::path root(test_root && test_root[0] ? test_root : "/sys/bus/usb/devices");
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return printers;
    }
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        const auto vendor = lower(read_small_file(entry.path() / "idVendor"));
        if (vendor.empty()) {
            continue;  // interfaces and hubs without ids
        }
        bool is_printer = false;
        std::string device_id;
        for (const auto& sub : fs::directory_iterator(entry.path(), ec)) {
            if (read_small_file(sub.path() / "bInterfaceClass") != "07") {
                continue;
            }
            is_printer = true;
            const auto id = read_small_file(sub.path() / "ieee1284_id");
            // Prefer the printer interface's ID over a fax interface's.
            const auto mdl = lower(device_id_field(id, "MDL"));
            const bool fax = mdl.size() >= 3 && mdl.compare(mdl.size() - 3, 3, "fax") == 0;
            if (!id.empty() && (device_id.empty() || !fax)) {
                device_id = id;
            }
        }
        if (!is_printer) {
            continue;
        }
        UsbPrinter printer;
        printer.vendor_id = vendor;
        printer.product_id = lower(read_small_file(entry.path() / "idProduct"));
        printer.manufacturer = read_small_file(entry.path() / "manufacturer");
        printer.product = read_small_file(entry.path() / "product");
        printer.serial = read_small_file(entry.path() / "serial");
        printer.device_id = device_id;
        printer.key = printer.vendor_id + ":" + printer.product_id + ":" + printer.serial;
        printers.push_back(std::move(printer));
    }
    std::sort(printers.begin(), printers.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    return printers;
}

} // namespace pb
