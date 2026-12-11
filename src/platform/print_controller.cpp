/*
 * SPDX-License-Identifier: MIT
 */

#include "print_controller.h"

#include "process.h"
#include "web_server.h"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <ifaddrs.h>
#include <net/if.h>
#include <random>
#include <set>
#include <sstream>

namespace pb {
namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxSetupLog = 40;

std::string default_data_dir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && xdg[0] == '/') {
        return (fs::path(xdg) / "printbridge").string();
    }
    if (const char* home = std::getenv("HOME"); home && home[0] == '/') {
        return (fs::path(home) / ".cache" / "printbridge").string();
    }
    return "/tmp/printbridge";
}

std::string default_config_dir() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] == '/') {
        return (fs::path(xdg) / "printbridge").string();
    }
    if (const char* home = std::getenv("HOME"); home && home[0] == '/') {
        return (fs::path(home) / ".config" / "printbridge").string();
    }
    return "/tmp/printbridge-config";
}

std::string timestamp_compact() {
    const auto now = std::chrono::system_clock::now();
    const auto t = std::chrono::system_clock::to_time_t(now);
    std::tm tm {};
    localtime_r(&t, &tm);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &tm);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    return std::string(buffer) + "-" + std::to_string(ms);
}

std::string last_line(const std::string& text) {
    std::string result;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        auto line = text.substr(start, end - start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (!line.empty()) {
            result = line;
        }
        start = end + 1;
    }
    if (result.size() > 120) {
        result = result.substr(0, 117) + "...";
    }
    return result;
}

bool ends_with(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// sudo -S reads the password from stdin. -k makes it ignore cached credentials so it
// always prompts, which guarantees the password is consumed by sudo and never leaks
// into the stdin of the command being run. -p '' suppresses the prompt text.
ProcessResult run_sudo(const std::string& password,
                       const std::vector<std::string>& argv,
                       int timeout_ms = 60000) {
    std::vector<std::string> full = {"sudo", "-S", "-k", "-p", ""};
    full.insert(full.end(), argv.begin(), argv.end());
    return run_process(full, password + "\n", timeout_ms);
}

bool sudo_rejected(const ProcessResult& result) {
    return result.output.find("incorrect password") != std::string::npos ||
           result.output.find("Sorry, try again") != std::string::npos ||
           result.output.find("not in the sudoers") != std::string::npos ||
           result.output.find("a password is required") != std::string::npos;
}

std::string newest_driver_package(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        return {};
    }
    fs::path best;
    fs::file_time_type best_time{};
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const auto name = entry.path().filename().string();
        if (!(ends_with(name, ".deb") || ends_with(name, ".tar.gz") || ends_with(name, ".tgz"))) {
            continue;
        }
        const auto time = entry.last_write_time(ec);
        if (best.empty() || time > best_time) {
            best = entry.path();
            best_time = time;
        }
    }
    return best.string();
}

} // namespace

std::string generate_pin(size_t digits) {
    std::random_device device;
    std::uniform_int_distribution<int> digit(0, 9);
    std::string pin;
    for (size_t i = 0; i < digits; ++i) {
        pin.push_back(static_cast<char>('0' + digit(device)));
    }
    return pin;
}

std::string primary_ipv4() {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) {
        return {};
    }
    std::string wlan;
    std::string eth;
    std::string other;
    for (auto* it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_UP) ||
            (it->ifa_flags & IFF_LOOPBACK)) {
            continue;
        }
        char buffer[INET_ADDRSTRLEN] = {};
        const auto* addr = reinterpret_cast<sockaddr_in*>(it->ifa_addr);
        inet_ntop(AF_INET, &addr->sin_addr, buffer, sizeof(buffer));
        const std::string name = it->ifa_name ? it->ifa_name : "";
        if (name.rfind("wlan", 0) == 0 && wlan.empty()) {
            wlan = buffer;
        }
        else if ((name.rfind("eth", 0) == 0 || name.rfind("en", 0) == 0) && eth.empty()) {
            eth = buffer;
        }
        else if (other.empty()) {
            other = buffer;
        }
    }
    freeifaddrs(list);
    if (!wlan.empty()) {
        return wlan;
    }
    return eth.empty() ? other : eth;
}

// ---- Snapshot / status helpers ----

std::string PrinterStatus::display_name() const {
    std::string name = queue;
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

int SetupStatus::pending() const {
    return static_cast<int>(std::count_if(detected.begin(), detected.end(), [](const DetectedPrinter& d) {
        return d.queue.empty() || d.choice_pending;
    }));
}

bool SetupStatus::complete() const {
    return cups_installed && !detected.empty() && pending() == 0 && all_shared;
}

const PrinterStatus* Snapshot::find(const std::string& queue) const {
    for (const auto& printer : printers) {
        if (printer.queue == queue) {
            return &printer;
        }
    }
    return nullptr;
}

std::string Snapshot::target_queue(const std::string& requested) const {
    if (!requested.empty() && find(requested)) {
        return requested;
    }
    if (!default_queue.empty() && find(default_queue)) {
        return default_queue;
    }
    return printers.empty() ? std::string() : printers.front().queue;
}

// ---- lifecycle ----

PrintController::PrintController(BridgeConfig config) : config_(std::move(config)) {
    if (config_.data_dir.empty()) {
        config_.data_dir = default_data_dir();
    }
    if (config_.config_dir.empty()) {
        config_.config_dir = default_config_dir();
    }
    snapshot_.pin = generate_pin(6);
    snapshot_.web_port = config_.web_port;
    load_choices();
}

PrintController::~PrintController() {
    stop();
}

std::string PrintController::spool_dir() const {
    return (fs::path(config_.data_dir) / "spool").string();
}

std::string PrintController::driver_dir() const {
    return (fs::path(config_.data_dir) / "driver").string();
}

std::string PrintController::choices_path() const {
    return (fs::path(config_.config_dir) / "drivers.conf").string();
}

void PrintController::start() {
    if (running_.exchange(true)) {
        return;
    }
    std::error_code ec;
    fs::create_directories(spool_dir(), ec);
    fs::create_directories(driver_dir(), ec);
    fs::permissions(config_.data_dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    for (const auto& entry : fs::directory_iterator(spool_dir(), ec)) {
        fs::remove(entry.path(), ec);  // leftovers from a crash
    }

    if (config_.start_web_server) {
        std::string pin;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pin = snapshot_.pin;
        }
        web_ = std::make_unique<WebServer>(*this, config_.web_port, pin);
        std::string error;
        const bool ok = web_->start(error);
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.web_running = ok;
        snapshot_.web_error = error;
        bump_version_locked();
    }

    worker_thread_ = std::thread([this] { worker_loop(); });
    poll_thread_ = std::thread([this] { poll_loop(); });
}

void PrintController::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(poll_mutex_);
        refresh_requested_ = true;
    }
    poll_cv_.notify_all();
    work_cv_.notify_all();
    if (web_) {
        web_->stop();
    }
    if (poll_thread_.joinable()) {
        poll_thread_.join();
    }
    if (worker_thread_.joinable()) {
        // A driver install can take minutes. Do not freeze the UI on exit: the child
        // processes run in their own process group and finish on their own.
        bool idle = false;
        for (int i = 0; i < 30 && !(idle = !worker_busy_); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (idle) {
            worker_thread_.join();
        }
        else {
            worker_thread_.detach();
        }
    }
    web_.reset();
}

Snapshot PrintController::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void PrintController::bump_version_locked() {
    ++snapshot_.version;
}

void PrintController::post_event(const std::string& text, bool error) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.last_event = BridgeEvent{++event_seq_, error, text};
    bump_version_locked();
}

void PrintController::request_refresh() {
    {
        std::lock_guard<std::mutex> lock(poll_mutex_);
        refresh_requested_ = true;
    }
    poll_cv_.notify_all();
}

void PrintController::poll_loop() {
    while (running_) {
        refresh_status();
        std::unique_lock<std::mutex> lock(poll_mutex_);
        poll_cv_.wait_for(lock, std::chrono::milliseconds(config_.poll_interval_ms),
                          [this] { return refresh_requested_ || !running_; });
        refresh_requested_ = false;
    }
}

void PrintController::refresh_status() {
    SetupStatus setup;
    setup.cups_installed = cups_tools_available();
    setup.driver_upload = newest_driver_package(driver_dir());
    const auto usb = find_usb_printers();

    std::vector<PrinterStatus> printers;
    std::vector<PrintJob> jobs;
    std::string def;
    if (setup.cups_installed) {
        def = default_queue();
        for (const auto& queue : list_queues()) {
            PrinterStatus printer;
            printer.queue = queue.name;
            printer.uri = queue.uri;
            printer.status = query_queue(queue.name);
            printer.is_default = queue.name == def;
            printer.usb = queue.uri.rfind("usb://", 0) == 0 || queue.uri.rfind("cnusb", 0) == 0;
            if (queue.uri.rfind("usb://", 0) == 0) {
                printer.connected = std::any_of(usb.begin(), usb.end(), [&](const UsbPrinter& u) {
                    return uri_matches_printer(queue.uri, u);
                });
            }
            for (auto job : printer.status.jobs) {
                job.queue = queue.name;
                jobs.push_back(std::move(job));
            }
            printers.push_back(std::move(printer));
        }
    }
    std::sort(jobs.begin(), jobs.end(), [](const PrintJob& a, const PrintJob& b) { return a.id < b.id; });

    setup.all_shared = true;
    for (const auto& printer : printers) {
        if (printer.usb && !printer.status.shared) {
            setup.all_shared = false;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& u : usb) {
            DetectedPrinter d;
            d.usb = u;
            for (const auto& printer : printers) {
                if (uri_matches_printer(printer.uri, u) && !is_fax_interface(printer.uri)) {
                    d.queue = printer.queue;
                    break;
                }
            }
            if (d.queue.empty()) {
                // A queue still bound to the fax interface counts as "needs setup".
                for (const auto& printer : printers) {
                    if (uri_matches_printer(printer.uri, u)) {
                        d.choice_pending = true;
                        d.queue = printer.queue;
                    }
                }
            }
            const auto it = choices_.find(u.key);
            if (it != choices_.end()) {
                d.chosen_driver = it->second.model;
                d.chosen_label = it->second.label;
                d.choice_pending = d.choice_pending || it->second.applied != it->second.model;
            }
            setup.detected.push_back(std::move(d));
        }
    }
    const auto ip = primary_ipv4();

    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.printers = std::move(printers);
    snapshot_.default_queue = def;
    snapshot_.jobs = std::move(jobs);
    snapshot_.setup = std::move(setup);
    snapshot_.ip = ip;
    if (web_) {
        snapshot_.web_running = web_->running();
    }
    bump_version_locked();
}

void PrintController::enqueue(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(work_mutex_);
        work_.push_back(std::move(task));
    }
    work_cv_.notify_one();
}

void PrintController::worker_loop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(work_mutex_);
            work_cv_.wait(lock, [this] { return !work_.empty() || !running_; });
            if (!running_ && work_.empty()) {
                return;
            }
            task = std::move(work_.front());
            work_.pop_front();
        }
        worker_busy_ = true;
        task();
        worker_busy_ = false;
        request_refresh();
    }
}

// ---- printing ----

std::string PrintController::new_spool_path(const std::string& prefix,
                                            const std::string& extension) const {
    return (fs::path(spool_dir()) / (prefix + "-" + timestamp_compact() + extension)).string();
}

CommandOutcome PrintController::print_file_now(const std::string& path,
                                               const PrintOptions& options,
                                               bool delete_after) {
    const auto queue = snapshot().target_queue(options.queue);
    PrintRequest request;
    request.queue = queue;
    request.file = fs::absolute(path).string();
    request.title = options.title.empty() ? fs::path(path).filename().string() : options.title;
    request.copies = options.copies;
    request.fit_to_page = options.fit_to_page;
    request.page_ranges = options.page_ranges;
    const auto ext = fs::path(path).extension().string();
    request.plain_text = ext == ".txt" || ext == ".TXT" || ext == ".md" || ext == ".log";

    CommandOutcome outcome;
    if (queue.empty()) {
        outcome.message = "No printer set up yet";
    }
    else {
        outcome = submit_print(request);
    }
    if (delete_after) {
        std::error_code ec;
        fs::remove(path, ec);
    }
    if (outcome.ok) {
        post_event(request.title + ": job " + std::to_string(outcome.job_id), false);
    }
    else {
        post_event("Print failed: " + outcome.message, true);
    }
    request_refresh();
    return outcome;
}

CommandOutcome PrintController::print_text_now(const std::string& text, const PrintOptions& options) {
    CommandOutcome outcome;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        outcome.message = "Nothing to print";
        post_event(outcome.message, true);
        return outcome;
    }
    const auto path = new_spool_path("note", ".txt");
    {
        std::ofstream file(path, std::ios::binary);
        if (!file) {
            outcome.message = "Cannot write spool file";
            post_event(outcome.message, true);
            return outcome;
        }
        file << text;
        if (text.back() != '\n') {
            file << '\n';
        }
    }
    PrintOptions text_options = options;
    if (text_options.title.empty()) {
        text_options.title = "Note";
    }
    return print_file_now(path, text_options, true);
}

CommandOutcome PrintController::cancel_now(int job_id) {
    auto outcome = cancel_job(job_id);
    post_event(outcome.message, !outcome.ok);
    request_refresh();
    return outcome;
}

CommandOutcome PrintController::set_default_now(const std::string& queue) {
    CommandOutcome outcome;
    if (!snapshot().find(queue)) {
        outcome.message = "Unknown printer";
        return outcome;
    }
    outcome = set_user_default(queue);
    request_refresh();
    return outcome;
}

void PrintController::print_file_async(const std::string& path, const PrintOptions& options) {
    enqueue([this, path, options] { print_file_now(path, options, false); });
}

void PrintController::print_text_async(const std::string& text, const PrintOptions& options) {
    enqueue([this, text, options] { print_text_now(text, options); });
}

void PrintController::print_test_page_async(const std::string& queue) {
    enqueue([this, queue] {
        const fs::path cups_test("/usr/share/cups/data/testprint");
        std::error_code ec;
        PrintOptions options;
        options.queue = queue;
        options.title = "PrintBridge test page";
        if (fs::exists(cups_test, ec)) {
            print_file_now(cups_test.string(), options, false);
            return;
        }
        print_text_now("PrintBridge test page\n\nIf you can read this, the CardputerZero\n"
                       "can print to this printer.\n",
                       options);
    });
}

void PrintController::cancel_async(int job_id) {
    enqueue([this, job_id] { cancel_now(job_id); });
}

void PrintController::set_default_async(const std::string& queue) {
    enqueue([this, queue] { set_default_now(queue); });
}

// ---- drivers ----

std::vector<DriverModel> PrintController::installed_drivers() {
    std::lock_guard<std::mutex> lock(drivers_mutex_);
    if (!drivers_loaded_) {
        drivers_ = list_installed_drivers();
        drivers_loaded_ = !drivers_.empty();
    }
    return drivers_;
}

void PrintController::invalidate_drivers() {
    std::lock_guard<std::mutex> lock(drivers_mutex_);
    drivers_.clear();
    drivers_loaded_ = false;
}

std::vector<DriverCandidate> PrintController::driver_candidates(const std::string& printer_key) {
    UsbPrinter printer;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& d : snapshot_.setup.detected) {
            if (d.usb.key == printer_key) {
                printer = d.usb;
                found = true;
            }
        }
    }
    if (!found) {
        return {};
    }
    return rank_drivers(installed_drivers(), printer.make(), printer.model(), printer.device_id);
}

CommandOutcome PrintController::choose_driver(const std::string& printer_key, const std::string& model) {
    CommandOutcome outcome;
    std::string label;
    if (!model.empty()) {
        const auto drivers = installed_drivers();
        const auto it = std::find_if(drivers.begin(), drivers.end(),
                                     [&](const DriverModel& d) { return d.name == model; });
        if (it == drivers.end()) {
            outcome.message = "Unknown driver";
            return outcome;
        }
        label = it->make_and_model.empty() ? it->name : it->make_and_model;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool known = std::any_of(snapshot_.setup.detected.begin(), snapshot_.setup.detected.end(),
                                       [&](const DetectedPrinter& d) { return d.usb.key == printer_key; });
        if (!known) {
            outcome.message = "Printer not connected";
            return outcome;
        }
        if (model.empty()) {
            choices_.erase(printer_key);
        }
        else {
            auto& choice = choices_[printer_key];
            choice.model = model;
            choice.label = label;
        }
        save_choices_locked();
    }
    outcome.ok = true;
    outcome.message = model.empty() ? "Driver choice cleared" : "Driver saved. Run Setup on the Cardputer.";
    post_event(outcome.message, false);
    request_refresh();
    return outcome;
}

// drivers.conf: one line per printer, tab separated: key, model, applied model, label.
void PrintController::load_choices() {
    std::ifstream file(choices_path());
    std::string line;
    while (std::getline(file, line)) {
        std::vector<std::string> fields;
        std::istringstream stream(line);
        std::string field;
        while (std::getline(stream, field, '\t')) {
            fields.push_back(field);
        }
        if (fields.size() >= 2 && !fields[0].empty()) {
            DriverChoice choice;
            choice.model = fields[1];
            choice.applied = fields.size() > 2 ? fields[2] : std::string();
            choice.label = fields.size() > 3 ? fields[3] : std::string();
            choices_[fields[0]] = choice;
        }
    }
}

void PrintController::save_choices_locked() const {
    std::error_code ec;
    fs::create_directories(config_.config_dir, ec);
    const auto tmp = choices_path() + ".tmp";
    {
        std::ofstream file(tmp, std::ios::trunc);
        for (const auto& [key, choice] : choices_) {
            file << key << '\t' << choice.model << '\t' << choice.applied << '\t' << choice.label << '\n';
        }
    }
    fs::rename(tmp, choices_path(), ec);
}

void PrintController::driver_uploaded(const std::string& path) {
    post_event("Driver received: " + fs::path(path).filename().string() + ". Run Setup.", false);
    request_refresh();
}

// ---- setup ----

void PrintController::setup_log(const std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.setup_log.push_back(line);
    if (snapshot_.setup_log.size() > kMaxSetupLog) {
        snapshot_.setup_log.erase(snapshot_.setup_log.begin());
    }
    bump_version_locked();
}

void PrintController::run_setup_async(std::string password) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.setup_running) {
            return;
        }
        snapshot_.setup_running = true;
        snapshot_.setup_log.clear();
        bump_version_locked();
    }
    enqueue([this, password = std::move(password)]() mutable {
        run_setup(password);
        std::fill(password.begin(), password.end(), '\0');
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.setup_running = false;
        bump_version_locked();
    });
}

bool PrintController::install_driver(const std::string& password, const std::string& package) {
    std::error_code ec;
    std::vector<std::string> debs;
    if (ends_with(package, ".deb")) {
        debs.push_back(package);
    }
    else {
        setup_log("Unpacking driver archive...");
        const auto extract_dir = fs::path(driver_dir()) / "extract";
        fs::remove_all(extract_dir, ec);
        fs::create_directories(extract_dir, ec);
        const auto tar = run_process({"tar", "-xzf", package, "-C", extract_dir.string(), "--wildcards",
                                      "--no-anchored", "*arm64.deb", "*aarch64.deb", "*_all.deb"},
                                     {}, 300000);
        // tar exits non-zero when a pattern matched nothing; check the files instead.
        std::vector<fs::path> found;
        for (auto it = fs::recursive_directory_iterator(extract_dir, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".deb") {
                found.push_back(it->path());
            }
        }
        if (found.empty()) {
            setup_log("No ARM64 .deb found in the archive (driver may be PC-only)");
            if (!tar.output.empty()) {
                setup_log(last_line(tar.output));
            }
            return false;
        }
        // Canon ships one package per region; any one carries every PPD. Install one.
        std::vector<fs::path> canon;
        std::copy_if(found.begin(), found.end(), std::back_inserter(canon), [](const fs::path& p) {
            return p.filename().string().find("cnrdrvcups") != std::string::npos;
        });
        if (!canon.empty()) {
            std::sort(canon.begin(), canon.end(), [](const fs::path& a, const fs::path& b) {
                const auto score = [](const fs::path& p) {
                    const auto name = p.filename().string();
                    if (name.find("-uk_") != std::string::npos) return 0;
                    if (name.find("-us_") != std::string::npos) return 1;
                    return 2;
                };
                return score(a) < score(b);
            });
            debs.push_back(canon.front().string());
        }
        else {
            for (const auto& p : found) {
                debs.push_back(p.string());
            }
        }
    }

    setup_log("Installing driver (can take a few minutes)...");
    std::vector<std::string> argv;
    if (program_exists("apt-get")) {
        argv = {"apt-get", "install", "-y"};
    }
    else {
        argv = {"dpkg", "-i"};
    }
    argv.insert(argv.end(), debs.begin(), debs.end());
    const auto install = run_sudo(password, argv, 900000);
    if (install.exit_code != 0) {
        setup_log("Driver install failed: " + last_line(install.output));
        return false;
    }
    setup_log("Driver installed");
    fs::remove(package, ec);
    fs::remove_all(fs::path(driver_dir()) / "extract", ec);
    invalidate_drivers();
    return true;
}

void PrintController::run_setup(const std::string& password) {
    setup_log("Checking password...");
    const auto check = run_sudo(password, {"true"}, 20000);
    if (check.exit_code != 0 || sudo_rejected(check)) {
        setup_log(sudo_rejected(check) || check.exit_code == 1 ? "Password rejected"
                                                               : "sudo failed: " + last_line(check.output));
        post_event("Setup: password rejected", true);
        return;
    }
    if (!cups_tools_available()) {
        setup_log("CUPS is missing. Reinstall this app so its dependencies install.");
        post_event("Setup failed: CUPS missing", true);
        return;
    }

    // 1. Install an uploaded driver package first, so new printers can use it.
    const auto package = newest_driver_package(driver_dir());
    if (!package.empty() && !install_driver(password, package)) {
        post_event("Setup: driver install failed", true);
        return;
    }

    // 2. What is plugged in, and what CUPS can reach.
    const auto usb = find_usb_printers();
    if (usb.empty()) {
        setup_log("No USB printer found. Plug one in and switch it on.");
    }
    setup_log("Asking CUPS for USB devices...");
    const auto devices = parse_lpinfo_devices(
        run_sudo(password, {"lpinfo", "-l", "-v", "--include-schemes", "usb"}, 90000).output);
    auto queues = list_queues();
    std::vector<std::string> names;
    for (const auto& q : queues) {
        names.push_back(q.name);
    }
    std::vector<DriverModel> drivers;
    std::map<std::string, DriverChoice> choices;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        choices = choices_;
    }

    int added = 0;
    int problems = 0;
    for (const auto& printer : usb) {
        const auto name = printer.display_name();
        const auto uri = pick_device_uri(devices, printer);

        // Existing queue for this printer?
        std::string queue;
        std::string queue_uri;
        for (const auto& q : queues) {
            if (uri_matches_printer(q.uri, printer)) {
                queue = q.name;
                queue_uri = q.uri;
                if (!is_fax_interface(q.uri)) {
                    break;
                }
            }
        }

        const auto choice = choices.find(printer.key);
        std::string model = choice != choices.end() ? choice->second.model : std::string();

        if (!queue.empty()) {
            if (is_fax_interface(queue_uri) && !uri.empty()) {
                const auto fix = run_sudo(password, {"lpadmin", "-p", queue, "-v", uri}, 60000);
                setup_log(fix.exit_code == 0 ? queue + ": moved off the fax interface"
                                             : queue + ": could not fix URI: " + last_line(fix.output));
            }
            if (!model.empty() && choice->second.applied != model) {
                const auto change = run_sudo(password, {"lpadmin", "-p", queue, "-m", model}, 120000);
                if (change.exit_code == 0) {
                    setup_log(queue + ": driver changed");
                    std::lock_guard<std::mutex> lock(mutex_);
                    choices_[printer.key].applied = model;
                    save_choices_locked();
                }
                else {
                    setup_log(queue + ": driver change failed: " + last_line(change.output));
                    ++problems;
                }
            }
            else {
                setup_log(queue + ": already set up");
            }
            continue;
        }

        if (uri.empty()) {
            setup_log(name + ": CUPS cannot see it (cable / power?)");
            ++problems;
            continue;
        }
        if (model.empty()) {
            if (drivers.empty()) {
                setup_log("Matching drivers (first time can take a minute)...");
                drivers = installed_drivers();
            }
            const auto ranked = rank_drivers(drivers, printer.make(), printer.model(), printer.device_id, 1);
            if (ranked.empty()) {
                setup_log(name + ": no driver. " + driver_hint_for_vendor(printer.vendor_id));
                ++problems;
                continue;
            }
            model = ranked.front().name;
            setup_log(name + ": " + ranked.front().label);
        }

        const auto queue_name = make_queue_name(printer.make(), printer.model(), names);
        const auto admin = run_sudo(password,
                                    {"lpadmin", "-p", queue_name, "-E", "-v", uri, "-m", model,
                                     "-D", name, "-L", config_.location,
                                     "-o", "printer-is-shared=true",
                                     "-o", "printer-error-policy=retry-job"},
                                    120000);
        if (admin.exit_code != 0) {
            setup_log(name + ": lpadmin failed: " + last_line(admin.output));
            ++problems;
            continue;
        }
        run_sudo(password, {"cupsenable", queue_name});
        run_sudo(password, {"cupsaccept", queue_name});
        names.push_back(queue_name);
        queues.push_back({queue_name, uri});
        ++added;
        setup_log("Added " + queue_name);
        std::lock_guard<std::mutex> lock(mutex_);
        if (choices_.count(printer.key)) {
            choices_[printer.key].applied = model;
            save_choices_locked();
        }
    }

    // 3. Share every local USB queue, and make sure there is a default printer.
    for (const auto& q : queues) {
        if (q.uri.rfind("usb://", 0) == 0 || q.uri.rfind("cnusb", 0) == 0) {
            run_sudo(password, {"lpadmin", "-p", q.name, "-o", "printer-is-shared=true"});
        }
    }
    if (!queues.empty() && default_queue().empty()) {
        run_sudo(password, {"lpadmin", "-d", queues.front().name});
    }
    if (!queues.empty()) {
        const auto share = run_sudo(password, {"cupsctl", "--share-printers"}, 60000);
        if (share.exit_code != 0) {
            setup_log("Sharing failed: " + last_line(share.output));
            post_event("Setup: sharing could not be enabled", true);
            return;
        }
        setup_log("Network sharing on (AirPrint / IPP)");
    }

    if (problems > 0) {
        setup_log("Done with " + std::to_string(problems) + " problem(s). See above.");
        post_event("Setup finished with problems", true);
    }
    else {
        setup_log(added > 0 ? "Done. Press T to print a test page." : "Done. Everything was already set up.");
        post_event(added > 0 ? "Setup complete: " + std::to_string(added) + " printer(s) added" : "Setup complete",
                   false);
    }
}

} // namespace pb
