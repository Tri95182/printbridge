/*
 * SPDX-License-Identifier: MIT
 */

#include "files_screen.h"

#include "linux_input.h"
#include "screen_util.h"

#include <algorithm>

namespace screen {
using namespace util;

FilesScreen::FilesScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    platform::set_screen_key_listener(key_cb, this);
}

FilesScreen::~FilesScreen() {
    platform::clear_screen_key_listener(key_cb, this);
}

void FilesScreen::build_content(lv_obj_t* content) {
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    auto* regular = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    auto* bold = assets().load_standard_font(12);
    auto* dm = view_model().dark_mode_subject();

    lv_obj_set_style_pad_hor(content, 6, 0);
    lv_obj_set_style_pad_top(content, 3, 0);

    header_ = make_label(content, bold, &lv_font_montserrat_12);
    single_line(header_, 250);
    lv_obj_align(header_, LV_ALIGN_TOP_LEFT, 4, 0);
    reactive::bind_theme(header_, dm, reactive::ThemeRole::Text);
    counter_ = make_label(content, regular, &lv_font_montserrat_12);
    lv_obj_align(counter_, LV_ALIGN_TOP_RIGHT, -4, 0);

    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        row.box = make_box(content);
        lv_obj_set_size(row.box, LV_PCT(100), 18);
        lv_obj_align(row.box, LV_ALIGN_TOP_LEFT, 0, 17 + static_cast<int32_t>(i) * 18);
        row.icon = make_label(row.box, icon_font, &lv_font_montserrat_12, kIconFile);
        lv_obj_align(row.icon, LV_ALIGN_LEFT_MID, 4, 0);
        row.name = make_label(row.box, regular, &lv_font_montserrat_12);
        single_line(row.name, 196);
        lv_obj_align(row.name, LV_ALIGN_LEFT_MID, 22, 0);
        reactive::bind_theme(row.name, dm, reactive::ThemeRole::Text);
        row.meta = make_label(row.box, regular, &lv_font_montserrat_12);
        lv_obj_align(row.meta, LV_ALIGN_RIGHT_MID, -4, 0);
    }

    empty_ = make_label(content, regular, &lv_font_montserrat_12,
                        "No printable files yet.\nCopy PDFs or photos to ~/Print,\nor print from the web page.");
    lv_obj_set_style_text_align(empty_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(empty_, LV_ALIGN_CENTER, 0, 6);

    reactive::observe_obj(content, view_model().files_subject(), changed_cb, this);
    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void FilesScreen::render() {
    const auto& model = view_model().model();
    const auto& files = model.files();
    const auto colors = view::palette(view_model().is_dark_mode());

    const auto* printer = view_model().snapshot().find(view_model().current_printer());
    const auto target = printer ? printer->display_name() : std::string("no printer");
    lv_label_set_text_fmt(header_, "%dx  ->  %s", model.copies(), target.c_str());
    lv_label_set_text_fmt(counter_, "%u / %u", files.empty() ? 0U : static_cast<unsigned>(model.file_index() + 1),
                          static_cast<unsigned>(files.size()));
    lv_obj_set_style_text_color(counter_, colors.text_disabled, 0);
    set_hidden(empty_, !files.empty());
    lv_obj_set_style_text_color(empty_, colors.text_disabled, 0);

    // Window of rows that keeps the selection visible.
    size_t first = 0;
    if (files.size() > kRows) {
        const size_t sel = model.file_index();
        first = sel >= kRows / 2 ? sel - kRows / 2 : 0;
        first = std::min(first, files.size() - kRows);
    }
    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        const size_t index = first + i;
        if (index >= files.size()) {
            set_hidden(row.box, true);
            continue;
        }
        set_hidden(row.box, false);
        const auto& file = files[index];
        const bool selected = index == model.file_index();
        style_row(row.box, selected, colors);
        lv_label_set_text(row.icon, icon_for_file(file.name));
        lv_obj_set_style_text_color(row.icon, selected ? colors.primary : colors.text_disabled, 0);
        lv_label_set_text(row.name, file.name.c_str());
        lv_label_set_text(row.meta, (file.folder + " " + human_size(file.size)).c_str());
        lv_obj_set_style_text_color(row.meta, selected ? colors.text : colors.text_disabled, 0);
    }
}

void FilesScreen::changed_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<FilesScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

bool FilesScreen::key_cb(uint32_t key, void* user_data) {
    auto* self = static_cast<FilesScreen*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model();
    switch (key) {
        case LV_KEY_UP:
        case 'f':
        case 'F':
            vm.move_file_selection(-1);
            return true;
        case LV_KEY_DOWN:
        case 'x':
        case 'X':
            vm.move_file_selection(1);
            return true;
        case LV_KEY_LEFT:
        case 'z':
        case 'Z':
            vm.adjust_copies(-1);
            return true;
        case LV_KEY_RIGHT:
        case 'c':
        case 'C':
            vm.adjust_copies(1);
            return true;
        case LV_KEY_ENTER:
        case 'p':
        case 'P':
            vm.print_selected_file();
            return true;
        case 'r':
        case 'R':
            vm.refresh_files();
            return true;
        default:
            return true;  // swallow other keys so they do not trigger hidden nav actions
    }
}

} // namespace screen
