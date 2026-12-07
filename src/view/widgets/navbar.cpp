/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "navbar.h"

#include "asset_manager.h"
#include "bindings.h"
#include "linux_input.h"
#include "theme.h"
#include "ui_const.h"

namespace view::widgets {
namespace {

// Phosphor-Fill: sign-out, folder, note-pencil, list-bullets, gear-six
constexpr std::array<const char*, 5> kHomeIcons = {"", "", "", "", ""};

// Recommended icon centres from cp0-keys: 49, 105, 161, 217, 273 (step 56).
constexpr std::array<int32_t, 5> kNavButtonXOffsets = {30, 17, 2, -15, -30};

struct Hint {
    const char* key;
    const char* action;
};

using HintSet = std::array<Hint, 4>;

constexpr HintSet kFilesHints = {{{"ESC", "Back"}, {"F/X", "Pick"}, {"Z/C", "Copies"}, {"ENTER", "Print"}}};
constexpr HintSet kNoteHints = {{{"ESC", "Back"}, {"TAB", "Print"}, {"DEL", "Clear"}, {nullptr, nullptr}}};
constexpr HintSet kQueueHints = {{{"ESC", "Back"}, {"F/X", "Pick"}, {"BKSP", "Cancel job"}, {nullptr, nullptr}}};
constexpr HintSet kSetupHints = {{{"ESC", "Back"}, {"ENTER", "Setup"}, {"T", "Test page"}, {nullptr, nullptr}}};

const HintSet* hints_for(model::AppPage page) {
    switch (page) {
        case model::AppPage::Files:
            return &kFilesHints;
        case model::AppPage::Note:
            return &kNoteHints;
        case model::AppPage::Queue:
            return &kQueueHints;
        case model::AppPage::Setup:
            return &kSetupHints;
        case model::AppPage::Home:
        default:
            return nullptr;
    }
}

viewmodel::BaseViewModel* vm_from(lv_event_t* event) {
    return static_cast<viewmodel::BaseViewModel*>(lv_event_get_user_data(event));
}

} // namespace

NavBar::NavBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseWidgets(parent), view_model_(view_model), assets_(assets) {}

NavBar::~NavBar() {
    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        if (icon_buttons_[i]) {
            platform::unregister_nav_button(i, icon_buttons_[i]->root());
        }
    }
    if (page_observer_) {
        lv_observer_remove(page_observer_);
        page_observer_ = nullptr;
    }
    if (theme_observer_) {
        lv_observer_remove(theme_observer_);
        theme_observer_ = nullptr;
    }
}

void NavBar::build() {
    if (core_obj_) {
        return;
    }

    core_obj_ = lv_obj_create(parent_);
    lv_obj_remove_style_all(core_obj_);
    lv_obj_set_size(core_obj_, LV_PCT(100), kNavBarHeight);
    lv_obj_align(core_obj_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(core_obj_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(core_obj_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(core_obj_, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(core_obj_, 8, 0);
    lv_obj_set_style_pad_right(core_obj_, 8, 0);
    reactive::bind_theme(core_obj_, view_model_.dark_mode_subject(), reactive::ThemeRole::Bar);

    create_icon_buttons();
    create_shortcut_hints();
    page_observer_ = reactive::observe_obj(core_obj_, view_model_.current_page_subject(), update_cb, this);
    theme_observer_ = reactive::observe_obj(core_obj_, view_model_.dark_mode_subject(), update_cb, this);
    update();
}

void NavBar::create_shortcut_hints() {
    shortcut_bar_ = lv_obj_create(core_obj_);
    lv_obj_remove_style_all(shortcut_bar_);
    lv_obj_set_size(shortcut_bar_, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(shortcut_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(shortcut_bar_, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(shortcut_bar_, LV_OBJ_FLAG_SCROLLABLE);

    const lv_font_t* key_font = assets_.load_standard_font(12);
    const lv_font_t* text_font = assets_.load_standard_font(12, app::StandardFontWeight::Regular);

    for (size_t i = 0; i < kMaxHints; ++i) {
        auto* item = lv_obj_create(shortcut_bar_);
        lv_obj_remove_style_all(item);
        lv_obj_set_size(item, LV_SIZE_CONTENT, LV_PCT(100));
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(item, 3, 0);
        lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);
        hint_items_[i] = item;

        hint_keys_[i] = lv_label_create(item);
        lv_obj_set_style_text_font(hint_keys_[i], key_font ? key_font : &lv_font_montserrat_12, 0);
        hint_labels_[i] = lv_label_create(item);
        lv_obj_set_style_text_font(hint_labels_[i], text_font ? text_font : &lv_font_montserrat_12, 0);
        reactive::bind_theme(hint_labels_[i], view_model_.dark_mode_subject(), reactive::ThemeRole::Text);
    }
}

void NavBar::create_icon_buttons() {
    const auto light_color = view::palette(false).text;
    const auto dark_color = view::palette(true).text;
    icon_font_ = assets_.load_font("Phosphor-Fill.ttf", 22);

    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        icon_buttons_[i] = std::make_unique<IconButton>(core_obj_,
                                                        view_model_,
                                                        32,
                                                        24,
                                                        kHomeIcons[i],
                                                        icon_font_ ? icon_font_ : &lv_font_montserrat_14,
                                                        light_color,
                                                        dark_color,
                                                        nullptr,
                                                        &view_model_,
                                                        true);
        icon_buttons_[i]->build();
        lv_obj_set_style_translate_x(icon_buttons_[i]->root(), kNavButtonXOffsets[i], 0);
        platform::register_nav_button(i, icon_buttons_[i]->root());
    }
    const std::array<lv_event_cb_t, 5> callbacks = {quit_cb, files_cb, note_cb, queue_cb, setup_cb};
    for (size_t i = 0; i < icon_buttons_.size(); ++i) {
        lv_obj_add_event_cb(icon_buttons_[i]->root(), callbacks[i], LV_EVENT_CLICKED, &view_model_);
    }
}

void NavBar::update() {
    const auto page = view_model_.current_page();
    const auto* hints = hints_for(page);
    const bool home = hints == nullptr;
    const auto colors = view::palette(view_model_.is_dark_mode());

    // In shortcut mode the digit keys are not routed to the (hidden) icon buttons.
    platform::set_nav_shortcut_mode(!home);

    for (auto& button : icon_buttons_) {
        if (!button || !button->root()) {
            continue;
        }
        if (home) {
            lv_obj_remove_flag(button->root(), LV_OBJ_FLAG_HIDDEN);
        }
        else {
            lv_obj_add_flag(button->root(), LV_OBJ_FLAG_HIDDEN);
        }
        button->set_enabled(home);
    }

    if (home) {
        lv_obj_add_flag(shortcut_bar_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(shortcut_bar_, LV_OBJ_FLAG_HIDDEN);
    for (size_t i = 0; i < kMaxHints; ++i) {
        const auto& hint = (*hints)[i];
        if (!hint.key) {
            lv_obj_add_flag(hint_items_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(hint_items_[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(hint_keys_[i], hint.key);
        lv_label_set_text(hint_labels_[i], hint.action);
        lv_obj_set_style_text_color(hint_keys_[i], colors.primary, 0);
    }
}

void NavBar::quit_cb(lv_event_t* event) {
    if (auto* vm = vm_from(event)) vm->request_quit();
}

void NavBar::files_cb(lv_event_t* event) {
    if (auto* vm = vm_from(event)) vm->show_page(model::AppPage::Files);
}

void NavBar::note_cb(lv_event_t* event) {
    if (auto* vm = vm_from(event)) vm->show_page(model::AppPage::Note);
}

void NavBar::queue_cb(lv_event_t* event) {
    if (auto* vm = vm_from(event)) vm->show_page(model::AppPage::Queue);
}

void NavBar::setup_cb(lv_event_t* event) {
    if (auto* vm = vm_from(event)) vm->show_page(model::AppPage::Setup);
}

void NavBar::update_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* nav_bar = static_cast<NavBar*>(lv_observer_get_user_data(observer));
    if (nav_bar) {
        nav_bar->update();
    }
}

} // namespace view::widgets
