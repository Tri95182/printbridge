/*
 * SPDX-License-Identifier: MIT
 */

#include "queue_screen.h"

#include "linux_input.h"
#include "screen_util.h"

#include <algorithm>

namespace screen {
using namespace util;

QueueScreen::QueueScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    platform::set_screen_key_listener(key_cb, this);
}

QueueScreen::~QueueScreen() {
    platform::clear_screen_key_listener(key_cb, this);
}

void QueueScreen::build_content(lv_obj_t* content) {
    auto* regular = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    auto* bold = assets().load_standard_font(12);
    auto* small = assets().load_standard_font(10, app::StandardFontWeight::Regular);
    auto* dm = view_model().dark_mode_subject();

    lv_obj_set_style_pad_hor(content, 6, 0);
    lv_obj_set_style_pad_top(content, 3, 0);

    header_ = make_label(content, bold, &lv_font_montserrat_12);
    lv_obj_align(header_, LV_ALIGN_TOP_LEFT, 4, 0);
    reactive::bind_theme(header_, dm, reactive::ThemeRole::Text);

    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        row.box = make_box(content);
        lv_obj_set_size(row.box, LV_PCT(100), 22);
        lv_obj_align(row.box, LV_ALIGN_TOP_LEFT, 0, 18 + static_cast<int32_t>(i) * 22);
        row.title = make_label(row.box, regular, &lv_font_montserrat_12);
        single_line(row.title, 150);
        lv_obj_align(row.title, LV_ALIGN_LEFT_MID, 6, 0);
        reactive::bind_theme(row.title, dm, reactive::ThemeRole::Text);
        row.meta = make_label(row.box, small, &lv_font_montserrat_10);
        lv_obj_align(row.meta, LV_ALIGN_RIGHT_MID, -6, 0);
    }

    empty_ = make_label(content, regular, &lv_font_montserrat_12,
                        "Queue is empty.\nPrint from Files, Note, the web page,\nor any phone or PC on your network.");
    lv_obj_set_style_text_align(empty_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(empty_, LV_ALIGN_CENTER, 0, 6);

    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void QueueScreen::render() {
    const auto& snap = view_model().snapshot();
    const auto& jobs = snap.jobs;
    const auto colors = view::palette(view_model().is_dark_mode());
    const size_t selected = std::min(view_model().job_index(), jobs.empty() ? 0 : jobs.size() - 1);

    lv_label_set_text_fmt(header_, "%u job%s on %u printer%s", static_cast<unsigned>(jobs.size()),
                          jobs.size() == 1 ? "" : "s", static_cast<unsigned>(snap.printers.size()),
                          snap.printers.size() == 1 ? "" : "s");
    set_hidden(empty_, !jobs.empty());
    lv_obj_set_style_text_color(empty_, colors.text_disabled, 0);

    size_t first = 0;
    if (jobs.size() > kRows) {
        first = selected >= kRows / 2 ? selected - kRows / 2 : 0;
        first = std::min(first, jobs.size() - kRows);
    }
    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        const size_t index = first + i;
        if (index >= jobs.size()) {
            set_hidden(row.box, true);
            continue;
        }
        set_hidden(row.box, false);
        const auto& job = jobs[index];
        style_row(row.box, index == selected, colors);
        lv_label_set_text(row.title, job.title.c_str());
        auto printer = job.queue;
        std::replace(printer.begin(), printer.end(), '_', ' ');
        if (printer.size() > 14) {
            printer = printer.substr(0, 13) + "~";
        }
        lv_label_set_text_fmt(row.meta, "#%d %s %s", job.id, printer.c_str(), job.rank.c_str());
        lv_obj_set_style_text_color(row.meta, job.rank == "active" ? colors.warning : colors.text_disabled, 0);
    }
}

void QueueScreen::changed_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<QueueScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

bool QueueScreen::key_cb(uint32_t key, void* user_data) {
    auto* self = static_cast<QueueScreen*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model();
    switch (key) {
        case LV_KEY_UP:
        case 'f':
        case 'F':
            vm.move_job_selection(-1);
            return true;
        case LV_KEY_DOWN:
        case 'x':
        case 'X':
            vm.move_job_selection(1);
            return true;
        case LV_KEY_BACKSPACE:
        case LV_KEY_DEL:
            vm.cancel_selected_job();
            return true;
        case 'r':
        case 'R':
            vm.refresh_status();
            return true;
        default:
            return true;
    }
}

} // namespace screen
