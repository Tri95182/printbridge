/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "base_model.h"

#include <algorithm>

namespace model {

const char* BaseModel::app_title() const {
    return "PrintBridge";
}

const char* BaseModel::page_title() const {
    switch (current_page_) {
        case AppPage::Files:
            return "Print a file";
        case AppPage::Note:
            return "Print a note";
        case AppPage::Queue:
            return "Print queue";
        case AppPage::Setup:
            return "Printer setup";
        case AppPage::Home:
        default:
            return app_title();
    }
}

bool BaseModel::dark_mode() const {
    return dark_mode_;
}

void BaseModel::set_dark_mode(bool enabled) {
    dark_mode_ = enabled;
}

void BaseModel::toggle_dark_mode() {
    dark_mode_ = !dark_mode_;
}

AppPage BaseModel::current_page() const {
    return current_page_;
}

void BaseModel::set_current_page(AppPage page) {
    if (page != AppPage::Setup) {
        set_password_mode(false);
    }
    current_page_ = page;
}

void BaseModel::set_files(std::vector<FileEntry> files) {
    files_ = std::move(files);
    if (file_index_ >= files_.size()) {
        file_index_ = files_.empty() ? 0 : files_.size() - 1;
    }
}

void BaseModel::move_file_index(int delta) {
    if (files_.empty()) {
        file_index_ = 0;
        return;
    }
    const auto count = static_cast<int>(files_.size());
    int next = static_cast<int>(file_index_) + delta;
    next = std::clamp(next, 0, count - 1);
    file_index_ = static_cast<size_t>(next);
}

const FileEntry* BaseModel::selected_file() const {
    return file_index_ < files_.size() ? &files_[file_index_] : nullptr;
}

void BaseModel::adjust_copies(int delta) {
    copies_ = std::clamp(copies_ + delta, 1, 20);
}

bool BaseModel::note_append(const std::string& utf8) {
    if (note_.size() + utf8.size() > kMaxNoteBytes) {
        return false;
    }
    note_ += utf8;
    return true;
}

void BaseModel::note_backspace() {
    if (note_.empty()) {
        return;
    }
    // Remove one UTF-8 code point.
    size_t cut = note_.size() - 1;
    while (cut > 0 && (static_cast<unsigned char>(note_[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    note_.erase(cut);
}

void BaseModel::set_password_mode(bool enabled) {
    password_mode_ = enabled;
    std::fill(password_.begin(), password_.end(), '\0');
    password_.clear();
}

void BaseModel::password_append(char c) {
    if (password_.size() < 128) {
        password_.push_back(c);
    }
}

void BaseModel::password_backspace() {
    if (!password_.empty()) {
        password_.pop_back();
    }
}

std::string BaseModel::take_password() {
    std::string out = password_;
    std::fill(password_.begin(), password_.end(), '\0');
    password_.clear();
    password_mode_ = false;
    return out;
}

} // namespace model
