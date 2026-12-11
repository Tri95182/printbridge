/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_model.h"
#include "print_controller.h"
#include "subjects.h"

#include "lvgl.h"

#include <memory>
#include <string>

namespace viewmodel {

class BaseViewModel {
public:
    BaseViewModel();
    ~BaseViewModel();

    BaseViewModel(const BaseViewModel&) = delete;
    BaseViewModel& operator=(const BaseViewModel&) = delete;

    // Starts the print controller (poll thread, worker, web server) and the UI sync timer.
    void start_services();
    void stop_services();

    lv_subject_t* title_subject();
    lv_subject_t* dark_mode_subject();
    lv_subject_t* current_page_subject();
    lv_subject_t* quit_requested_subject();
    lv_subject_t* status_subject();  // revision: printer snapshot changed
    lv_subject_t* files_subject();   // revision: file list / selection / copies changed
    lv_subject_t* note_subject();    // revision: note text changed
    lv_subject_t* setup_subject();   // revision: password entry changed
    lv_subject_t* event_subject();   // last event sequence number

    const model::BaseModel& model() const { return model_; }
    const pb::Snapshot& snapshot() const { return snapshot_; }
    const pb::BridgeEvent& last_event() const { return snapshot_.last_event; }
    std::string web_url() const;
    std::string ipp_url() const;

    bool is_dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    model::AppPage current_page() const;
    void show_page(model::AppPage page);
    void show_home_page();

    // Files
    void refresh_files();
    void move_file_selection(int delta);
    void adjust_copies(int delta);
    void print_selected_file();

    // Note
    void note_type(const std::string& utf8);
    void note_backspace();
    void note_clear();
    void print_note();

    // Queue
    size_t job_index() const { return model_.job_index(); }
    void move_job_selection(int delta);
    void cancel_selected_job();

    // Setup
    void begin_password();
    void cancel_password();
    void password_type(char c);
    void password_backspace();
    void submit_password();
    void print_test_page();
    void refresh_status();

    // Printer that Files / Note / test page print to (the CUPS default, else the first).
    std::string current_printer() const;
    // Picks the next / previous printer and makes it the default.
    void cycle_printer(int delta);

    void request_quit();

private:
    void publish_page();
    void bump(reactive::IntSubject& subject);
    static void sync_timer_cb(lv_timer_t* timer);
    void sync_from_controller();

    model::BaseModel model_;
    std::unique_ptr<pb::PrintController> controller_;
    pb::Snapshot snapshot_;
    lv_timer_t* sync_timer_{nullptr};

    reactive::StringSubject<32> title_subject_;
    reactive::BoolSubject dark_mode_subject_;
    reactive::IntSubject current_page_subject_;
    reactive::BoolSubject quit_requested_subject_;
    reactive::IntSubject status_subject_;
    reactive::IntSubject files_subject_;
    reactive::IntSubject note_subject_;
    reactive::IntSubject setup_subject_;
    reactive::IntSubject event_subject_;
};

} // namespace viewmodel
