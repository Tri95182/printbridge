/*
 * SPDX-License-Identifier: MIT
 */

#include "note_screen.h"

#include "linux_input.h"
#include "screen_util.h"

namespace screen {
using namespace util;

NoteScreen::NoteScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    platform::set_screen_key_listener(key_cb, this);
}

NoteScreen::~NoteScreen() {
    platform::clear_screen_key_listener(key_cb, this);
}

void NoteScreen::build_content(lv_obj_t* content) {
    auto* mono = assets().load_standard_font(13, app::StandardFontWeight::Regular);
    auto* small = assets().load_standard_font(11, app::StandardFontWeight::Regular);
    auto* dm = view_model().dark_mode_subject();

    scroller_ = lv_obj_create(content);
    lv_obj_remove_style_all(scroller_);
    lv_obj_set_size(scroller_, 304, 92);
    lv_obj_align(scroller_, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_border_width(scroller_, 1, 0);
    lv_obj_set_style_radius(scroller_, 4, 0);
    lv_obj_set_style_pad_all(scroller_, 4, 0);
    lv_obj_set_scrollbar_mode(scroller_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_scroll_dir(scroller_, LV_DIR_VER);

    text_ = make_label(scroller_, mono, &lv_font_montserrat_14);
    lv_label_set_long_mode(text_, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(text_, 292);
    reactive::bind_theme(text_, dm, reactive::ThemeRole::Text);

    count_ = make_label(content, small, &lv_font_montserrat_10);
    lv_obj_align(count_, LV_ALIGN_BOTTOM_RIGHT, -8, -1);

    reactive::observe_obj(content, view_model().note_subject(), changed_cb, this);
    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void NoteScreen::render() {
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto& note = view_model().model().note();
    lv_obj_set_style_border_color(scroller_, colors.border, 0);
    if (note.empty()) {
        lv_label_set_text(text_, "Start typing...");
        lv_obj_set_style_text_opa(text_, LV_OPA_50, 0);
    }
    else {
        lv_label_set_text(text_, (note + "_").c_str());
        lv_obj_set_style_text_opa(text_, LV_OPA_COVER, 0);
    }
    lv_obj_update_layout(scroller_);
    lv_obj_scroll_to_y(scroller_, LV_COORD_MAX, LV_ANIM_OFF);
    const auto* printer = view_model().snapshot().find(view_model().current_printer());
    const auto target = printer ? printer->display_name() : std::string("no printer");
    lv_label_set_text_fmt(count_, "%u chars  ->  %s", static_cast<unsigned>(note.size()), target.c_str());
    lv_obj_set_style_text_color(count_, colors.text_disabled, 0);
}

void NoteScreen::changed_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<NoteScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

bool NoteScreen::key_cb(uint32_t key, void* user_data) {
    auto* self = static_cast<NoteScreen*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model();
    switch (key) {
        case LV_KEY_NEXT:  // TAB
            vm.print_note();
            return true;
        case LV_KEY_ENTER:
            vm.note_type("\n");
            return true;
        case LV_KEY_BACKSPACE:
            vm.note_backspace();
            return true;
        case LV_KEY_DEL:
            vm.note_clear();
            return true;
        default:
            break;
    }
    if (key >= 32 && key < 127) {
        vm.note_type(std::string(1, static_cast<char>(key)));
    }
    return true;  // text mode: every key is text, never a shortcut
}

} // namespace screen
