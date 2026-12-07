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

PrintController::PrintController(BridgeConfig config) : config_(std::move(config)) {
    if (config_.data_dir.empty()) {
        config_.data_dir = default_data_dir();
    }
    // Host-side test hook: extra directory searched for the Canon PPD.
    if (const char* test_ppd = std::getenv("PB_TEST_PPD_DIR"); test_ppd && test_ppd[0]) {
        config_.extra_ppd_dirs.push_back(test_ppd);
    }
    snapshot_.pin = generate_pin(6);
    snapshot_.web_port = config_.web_port;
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

void PrintController::start() {
    if (running_.exchange(true)) {
        return;
    }
    std::error_code ec;
    fs::create_directories(spool_dir(), ec);
    fs::create_directories(driver_dir(), ec);
    fs::permissions(config_.data_dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    // Old spool files from a previous crash.
    for (const auto& entry : fs::directory_iterator(spool_dir(), ec)) {
        fs::remove(entry.path(), ec);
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
    setup.usb = find_usb_printer(config_.usb_vendor_id);
    setup.ppd = find_installed_ppd(config_.preferred_ppds, config_.model_keywords, config_.extra_ppd_dirs);
    setup.driver_upload = newest_driver_package(driver_dir());

    QueueStatus queue = query_queue(config_.queue);
    setup.queue_exists = queue.state != PrinterState::NotConfigured &&
                         queue.state != PrinterState::NoCups &&
                         !(queue.state == PrinterState::Unknown && !queue.reason.empty());
    setup.shared = queue.shared;
    const auto ip = primary_ipv4();

    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.queue = std::move(queue);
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

std::string PrintController::new_spool_path(const std::string& prefix,
                                            const std::string& extension) const {
    return (fs::path(spool_dir()) / (prefix + "-" + timestamp_compact() + extension)).string();
}

CommandOutcome PrintController::print_file_now(const std::string& path,
                                               const PrintOptions& options,
                                               bool delete_after) {
    PrintRequest request;
    request.queue = config_.queue;
    request.file = fs::absolute(path).string();
    request.title = options.title.empty() ? fs::path(path).filename().string() : options.title;
    request.copies = options.copies;
    request.fit_to_page = options.fit_to_page;
    request.page_ranges = options.page_ranges;
    const auto ext = fs::path(path).extension().string();
    request.plain_text = ext == ".txt" || ext == ".TXT" || ext == ".md" || ext == ".log";

    auto outcome = submit_print(request);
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
    auto outcome = cancel_job(config_.queue, job_id);
    post_event(outcome.message, !outcome.ok);
    request_refresh();
    return outcome;
}

void PrintController::print_file_async(const std::string& path, const PrintOptions& options) {
    enqueue([this, path, options] { print_file_now(path, options, false); });
}

void PrintController::print_text_async(const std::string& text, const PrintOptions& options) {
    enqueue([this, text, options] { print_text_now(text, options); });
}

void PrintController::print_test_page_async() {
    enqueue([this] {
        const fs::path cups_test("/usr/share/cups/data/testprint");
        std::error_code ec;
        PrintOptions options;
        options.title = "PrintBridge test page";
        if (fs::exists(cups_test, ec)) {
            print_file_now(cups_test.string(), options, false);
            return;
        }
        print_text_now("PrintBridge test page\n\nIf you can read this, the CardputerZero\n"
                       "can print to your Canon printer.\n",
                       options);
    });
}

void PrintController::cancel_async(int job_id) {
    enqueue([this, job_id] { cancel_now(job_id); });
}

void PrintController::driver_uploaded(const std::string& path) {
    post_event("Driver received: " + fs::path(path).filename().string() + ". Run Setup.", false);
    request_refresh();
}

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
    std::string deb = package;
    if (!ends_with(package, ".deb")) {
        setup_log("Unpacking Canon driver archive...");
        const auto extract_dir = fs::path(driver_dir()) / "extract";
        fs::remove_all(extract_dir, ec);
        fs::create_directories(extract_dir, ec);
        const auto tar = run_process({"tar", "-xzf", package, "-C", extract_dir.string(), "--wildcards",
                                      "--no-anchored", "*arm64.deb", "*aarch64.deb"},
                                     {}, 300000);
        // tar exits non-zero when one of the two patterns matched nothing; check files instead.
        std::vector<fs::path> debs;
        for (auto it = fs::recursive_directory_iterator(extract_dir, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".deb") {
                debs.push_back(it->path());
            }
        }
        if (debs.empty()) {
            setup_log("No ARM64 .deb found in the archive");
            if (!tar.output.empty()) {
                setup_log(last_line(tar.output));
            }
            return false;
        }
        // Canon ships region variants; any one of them carries the PPDs. Prefer -uk / -us.
        std::sort(debs.begin(), debs.end(), [](const fs::path& a, const fs::path& b) {
            const auto score = [](const fs::path& p) {
                const auto name = p.filename().string();
                if (name.find("cnrdrvcups") == std::string::npos) return 3;
                if (name.find("-uk_") != std::string::npos) return 0;
                if (name.find("-us_") != std::string::npos) return 1;
                return 2;
            };
            return score(a) < score(b);
        });
        deb = debs.front().string();
    }

    setup_log("Installing " + fs::path(deb).filename().string() + " (can take a few minutes)...");
    ProcessResult install;
    if (program_exists("apt-get")) {
        install = run_sudo(password, {"apt-get", "install", "-y", deb}, 900000);
    }
    else {
        install = run_sudo(password, {"dpkg", "-i", deb}, 900000);
    }
    if (install.exit_code != 0) {
        setup_log("Driver install failed: " + last_line(install.output));
        return false;
    }
    setup_log("Driver installed");
    return true;
}

void PrintController::run_setup(const std::string& password) {
    setup_log("Checking password...");
    const auto check = run_sudo(password, {"true"}, 20000);
    if (check.exit_code != 0 || sudo_rejected(check)) {
        setup_log(sudo_rejected(check) || check.exit_code == 1 ? "Password rejected" : "sudo failed: " + last_line(check.output));
        post_event("Setup: password rejected", true);
        return;
    }

    if (!cups_tools_available()) {
        setup_log("CUPS is missing. Reinstall this app so its dependencies install.");
        post_event("Setup failed: CUPS missing", true);
        return;
    }

    // 1. Driver
    auto ppd = find_installed_ppd(config_.preferred_ppds, config_.model_keywords, config_.extra_ppd_dirs);
    if (ppd.empty()) {
        const auto package = newest_driver_package(driver_dir());
        if (package.empty()) {
            setup_log("Canon driver not installed.");
            setup_log("Upload it on the web page (Setup section), then run Setup again.");
            post_event("Setup: upload the Canon driver first", true);
            return;
        }
        if (!install_driver(password, package)) {
            post_event("Setup: driver install failed", true);
            return;
        }
        ppd = find_installed_ppd(config_.preferred_ppds, config_.model_keywords, config_.extra_ppd_dirs);
        if (ppd.empty()) {
            setup_log("Driver installed but no L100/L170 PPD found.");
            post_event("Setup: printer model not in driver", true);
            return;
        }
    }
    setup_log("Driver: " + fs::path(ppd).filename().string());

    // 2. Find the printer on USB
    setup_log("Looking for the printer on USB...");
    const auto lpinfo = run_sudo(password, {"lpinfo", "-v", "--include-schemes", "usb"}, 90000);
    const auto uri = pick_usb_uri(lpinfo.output, config_.model_keywords);
    const auto current = query_queue(config_.queue);
    const bool queue_exists = current.state != PrinterState::NotConfigured &&
                              current.state != PrinterState::NoCups;

    if (uri.empty() && !queue_exists) {
        setup_log("No Canon printer found. Check USB cable and power,");
        setup_log("then run Setup again.");
        post_event("Setup: printer not found on USB", true);
        return;
    }

    // 3. Create / update the queue
    std::vector<std::string> lpadmin = {"lpadmin", "-p", config_.queue, "-E",
                                        "-D", config_.printer_description,
                                        "-L", "CardputerZero",
                                        "-o", "printer-is-shared=true",
                                        "-o", "printer-error-policy=retry-job"};
    if (!uri.empty()) {
        setup_log("Found " + uri.substr(0, uri.find('?')));
        lpadmin.push_back("-v");
        lpadmin.push_back(uri);
    }
    else {
        setup_log("Printer not on USB now; keeping existing queue");
    }
    lpadmin.push_back("-P");
    lpadmin.push_back(ppd);
    const auto admin = run_sudo(password, lpadmin, 60000);
    if (admin.exit_code != 0) {
        setup_log("lpadmin failed: " + last_line(admin.output));
        post_event("Setup: could not create queue", true);
        return;
    }
    setup_log("Queue " + config_.queue + " ready");

    run_sudo(password, {"cupsenable", config_.queue});
    run_sudo(password, {"cupsaccept", config_.queue});
    run_sudo(password, {"lpadmin", "-d", config_.queue});

    // 4. Share on the LAN (IPP / AirPrint / Mopria via Avahi)
    const auto share = run_sudo(password, {"cupsctl", "--share-printers"}, 60000);
    if (share.exit_code != 0) {
        setup_log("Sharing failed: " + last_line(share.output));
        post_event("Setup: sharing could not be enabled", true);
        return;
    }
    setup_log("Network sharing on (AirPrint / IPP)");
    setup_log("Done. Press T to print a test page.");
    post_event("Setup complete", false);
}

} // namespace pb
