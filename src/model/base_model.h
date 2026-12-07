/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace model {

enum class AppPage {
    Home  = 0,
    Files = 1,
    Note  = 2,
    Queue = 3,
    Setup = 4,
};

struct FileEntry {
    std::string path;
    std::string name;
    std::string folder;  // short folder label, e.g. "Print"
    long long size{0};
};

// Durable, UI-independent state. Printer state itself lives in pb::PrintController.
class BaseModel {
public:
    const char* app_title() const;
    const char* page_title() const;

    bool dark_mode() const;
    void set_dark_mode(bool enabled);
    void toggle_dark_mode();

    AppPage current_page() const;
    void set_current_page(AppPage page);

    // Files page
    const std::vector<FileEntry>& files() const { return files_; }
    void set_files(std::vector<FileEntry> files);
    size_t file_index() const { return file_index_; }
    void move_file_index(int delta);
    const FileEntry* selected_file() const;
    int copies() const { return copies_; }
    void adjust_copies(int delta);

    // Note page
    const std::string& note() const { return note_; }
    bool note_append(const std::string& utf8);
    void note_backspace();
    void note_clear() { note_.clear(); }

    // Queue page
    size_t job_index() const { return job_index_; }
    void set_job_index(size_t index) { job_index_ = index; }

    // Setup page password entry
    bool password_mode() const { return password_mode_; }
    void set_password_mode(bool enabled);
    const std::string& password() const { return password_; }
    void password_append(char c);
    void password_backspace();
    std::string take_password();

    static constexpr size_t kMaxNoteBytes = 8 * 1024;

private:
    bool dark_mode_ = false;
    AppPage current_page_ = AppPage::Home;
    std::vector<FileEntry> files_;
    size_t file_index_ = 0;
    int copies_ = 1;
    std::string note_;
    size_t job_index_ = 0;
    bool password_mode_ = false;
    std::string password_;
};

} // namespace model
