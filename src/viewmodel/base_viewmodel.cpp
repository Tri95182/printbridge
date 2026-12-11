/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "base_viewmodel.h"

#include "web_server.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>

namespace viewmodel {
namespace fs = std::filesystem;

namespace {

int page_to_int(model::AppPage page) {
    return static_cast<int>(page);
}

fs::path home_dir() {
    const char* home = std::getenv("HOME");
    return home && home[0] == '/' ? fs::path(home) : fs::path("/tmp");
}

// Folders scanned for printable files, in display order.
struct Folder {
    fs::path path;
    const char* label;
};

std::vector<Folder> print_folders() {
    const auto home = home_dir();
    return {
        {home / "Print", "Print"},
        {home / "Documents", "Documents"},
        {home / "Downloads", "Downloads"},
        {home / "Pictures" / "Screenshots", "Screenshots"},
        {home / "Pictures", "Pictures"},
    };
}

} // namespace

BaseViewModel::BaseViewModel()
    : title_subject_(model_.page_title()),
      dark_mode_subject_(model_.dark_mode()),
      current_page_subject_(page_to_int(model_.current_page())),
      quit_requested_subject_(false),
      status_subject_(0),
      files_subject_(0),
      note_subject_(0),
      setup_subject_(0),
      event_subject_(0) {}

BaseViewModel::~BaseViewModel() {
    stop_services();
}

void BaseViewModel::start_services() {
    if (controller_) {
        return;
    }
    controller_ = std::make_unique<pb::PrintController>();
    controller_->start();
    snapshot_ = controller_->snapshot();
    std::error_code ec;
    fs::create_directories(home_dir() / "Print", ec);
    sync_timer_ = lv_timer_create(sync_timer_cb, 250, this);
    refresh_files();
    bump(status_subject_);
}

void BaseViewModel::stop_services() {
    if (sync_timer_) {
        lv_timer_delete(sync_timer_);
        sync_timer_ = nullptr;
    }
    if (controller_) {
        controller_->stop();
        controller_.reset();
    }
}

void BaseViewModel::sync_timer_cb(lv_timer_t* timer) {
    auto* self = static_cast<BaseViewModel*>(lv_timer_get_user_data(timer));
    if (self) {
        self->sync_from_controller();
    }
}

void BaseViewModel::sync_from_controller() {
    if (!controller_) {
        return;
    }
    auto snap = controller_->snapshot();
    if (snap.version == snapshot_.version) {
        return;
    }
    const auto previous_event = snapshot_.last_event.seq;
    snapshot_ = std::move(snap);
    if (!snapshot_.jobs.empty() && model_.job_index() >= snapshot_.jobs.size()) {
        model_.set_job_index(snapshot_.jobs.size() - 1);
    }
    bump(status_subject_);
    if (snapshot_.last_event.seq != previous_event && snapshot_.last_event.seq > 0) {
        event_subject_.set(static_cast<int32_t>(snapshot_.last_event.seq));
    }
}

void BaseViewModel::bump(reactive::IntSubject& subject) {
    subject.set(subject.value() + 1);
}

lv_subject_t* BaseViewModel::title_subject() { return title_subject_.native(); }
lv_subject_t* BaseViewModel::dark_mode_subject() { return dark_mode_subject_.native(); }
lv_subject_t* BaseViewModel::current_page_subject() { return current_page_subject_.native(); }
lv_subject_t* BaseViewModel::quit_requested_subject() { return quit_requested_subject_.native(); }
lv_subject_t* BaseViewModel::status_subject() { return status_subject_.native(); }
lv_subject_t* BaseViewModel::files_subject() { return files_subject_.native(); }
lv_subject_t* BaseViewModel::note_subject() { return note_subject_.native(); }
lv_subject_t* BaseViewModel::setup_subject() { return setup_subject_.native(); }
lv_subject_t* BaseViewModel::event_subject() { return event_subject_.native(); }

std::string BaseViewModel::web_url() const {
    if (snapshot_.ip.empty()) {
        return {};
    }
    return "http://" + snapshot_.ip + ":" + std::to_string(snapshot_.web_port);
}

std::string BaseViewModel::ipp_url() const {
    if (snapshot_.ip.empty()) {
        return {};
    }
    const auto queue = snapshot_.target_queue();
    return queue.empty() ? std::string() : "http://" + snapshot_.ip + ":631/printers/" + queue;
}

bool BaseViewModel::is_dark_mode() const {
    return model_.dark_mode();
}

void BaseViewModel::set_dark_mode(bool enabled) {
    model_.set_dark_mode(enabled);
    dark_mode_subject_.set(model_.dark_mode());
}

void BaseViewModel::toggle_dark_mode() {
    model_.toggle_dark_mode();
    dark_mode_subject_.set(model_.dark_mode());
}

model::AppPage BaseViewModel::current_page() const {
    return model_.current_page();
}

void BaseViewModel::show_page(model::AppPage page) {
    model_.set_current_page(page);
    if (page == model::AppPage::Files) {
        refresh_files();
    }
    if (controller_ && (page == model::AppPage::Queue || page == model::AppPage::Setup)) {
        controller_->request_refresh();
    }
    publish_page();
}

void BaseViewModel::show_home_page() {
    show_page(model::AppPage::Home);
}

void BaseViewModel::publish_page() {
    title_subject_.set(model_.page_title());
    current_page_subject_.set(page_to_int(model_.current_page()));
    bump(setup_subject_);
}

void BaseViewModel::refresh_files() {
    std::vector<model::FileEntry> files;
    std::error_code ec;
    for (const auto& folder : print_folders()) {
        if (!fs::is_directory(folder.path, ec)) {
            continue;
        }
        std::vector<model::FileEntry> in_folder;
        for (const auto& entry : fs::directory_iterator(folder.path, fs::directory_options::skip_permission_denied, ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const auto name = entry.path().filename().string();
            if (name.empty() || name[0] == '.' || !pb::allowed_print_extension(name)) {
                continue;
            }
            model::FileEntry file;
            file.path = entry.path().string();
            file.name = name;
            file.folder = folder.label;
            file.size = static_cast<long long>(entry.file_size(ec));
            in_folder.push_back(std::move(file));
            if (in_folder.size() >= 200) {
                break;
            }
        }
        std::sort(in_folder.begin(), in_folder.end(),
                  [](const auto& a, const auto& b) { return a.name < b.name; });
        files.insert(files.end(), in_folder.begin(), in_folder.end());
    }
    model_.set_files(std::move(files));
    bump(files_subject_);
}

void BaseViewModel::move_file_selection(int delta) {
    model_.move_file_index(delta);
    bump(files_subject_);
}

void BaseViewModel::adjust_copies(int delta) {
    model_.adjust_copies(delta);
    bump(files_subject_);
}

void BaseViewModel::print_selected_file() {
    const auto* file = model_.selected_file();
    if (!file || !controller_) {
        return;
    }
    pb::PrintOptions options;
    options.queue = current_printer();
    options.copies = model_.copies();
    options.title = file->name;
    controller_->post_event("Sending " + file->name + "...", false);
    controller_->print_file_async(file->path, options);
}

void BaseViewModel::note_type(const std::string& utf8) {
    if (model_.note_append(utf8)) {
        bump(note_subject_);
    }
}

void BaseViewModel::note_backspace() {
    model_.note_backspace();
    bump(note_subject_);
}

void BaseViewModel::note_clear() {
    model_.note_clear();
    bump(note_subject_);
}

void BaseViewModel::print_note() {
    if (!controller_) {
        return;
    }
    if (model_.note().find_first_not_of(" \t\r\n") == std::string::npos) {
        controller_->post_event("Type something first", true);
        return;
    }
    controller_->post_event("Sending note...", false);
    pb::PrintOptions options;
    options.queue = current_printer();
    controller_->print_text_async(model_.note(), options);
}

void BaseViewModel::move_job_selection(int delta) {
    const auto count = snapshot_.jobs.size();
    if (count == 0) {
        model_.set_job_index(0);
    }
    else {
        const int next = std::clamp(static_cast<int>(model_.job_index()) + delta, 0, static_cast<int>(count) - 1);
        model_.set_job_index(static_cast<size_t>(next));
    }
    bump(status_subject_);
}

void BaseViewModel::cancel_selected_job() {
    if (!controller_ || snapshot_.jobs.empty()) {
        return;
    }
    const auto index = std::min(model_.job_index(), snapshot_.jobs.size() - 1);
    controller_->cancel_async(snapshot_.jobs[index].id);
}

void BaseViewModel::begin_password() {
    if (snapshot_.setup_running) {
        return;
    }
    model_.set_password_mode(true);
    bump(setup_subject_);
}

void BaseViewModel::cancel_password() {
    model_.set_password_mode(false);
    bump(setup_subject_);
}

void BaseViewModel::password_type(char c) {
    model_.password_append(c);
    bump(setup_subject_);
}

void BaseViewModel::password_backspace() {
    model_.password_backspace();
    bump(setup_subject_);
}

void BaseViewModel::submit_password() {
    if (!controller_) {
        return;
    }
    auto password = model_.take_password();
    bump(setup_subject_);
    controller_->run_setup_async(std::move(password));
}

void BaseViewModel::print_test_page() {
    if (controller_) {
        const auto queue = current_printer();
        if (queue.empty()) {
            controller_->post_event("No printer set up yet", true);
            return;
        }
        controller_->post_event("Sending test page...", false);
        controller_->print_test_page_async(queue);
    }
}

std::string BaseViewModel::current_printer() const {
    return snapshot_.target_queue();
}

void BaseViewModel::cycle_printer(int delta) {
    const auto& printers = snapshot_.printers;
    if (!controller_ || printers.size() < 2) {
        return;
    }
    const auto current = current_printer();
    int index = 0;
    for (size_t i = 0; i < printers.size(); ++i) {
        if (printers[i].queue == current) {
            index = static_cast<int>(i);
        }
    }
    const int count = static_cast<int>(printers.size());
    const auto& next = printers[static_cast<size_t>(((index + delta) % count + count) % count)];
    // Show the change right away; CUPS confirms on the next poll.
    snapshot_.default_queue = next.queue;
    for (auto& p : snapshot_.printers) {
        p.is_default = p.queue == next.queue;
    }
    bump(status_subject_);
    controller_->set_default_async(next.queue);
    controller_->post_event("Printing to " + next.display_name(), false);
}

void BaseViewModel::refresh_status() {
    if (controller_) {
        controller_->request_refresh();
    }
}

void BaseViewModel::request_quit() {
    quit_requested_subject_.set(true);
}

} // namespace viewmodel
