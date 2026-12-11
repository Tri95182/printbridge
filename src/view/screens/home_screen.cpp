/*
 * SPDX-License-Identifier: MIT
 */

#include "home_screen.h"

#include "linux_input.h"
#include "screen_util.h"

#include <algorithm>

namespace screen {
using namespace util;

HomeScreen::HomeScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    platform::set_screen_key_listener(key_cb, this);
}

HomeScreen::~HomeScreen() {
    platform::clear_screen_key_listener(key_cb, this);
}

void HomeScreen::build_content(lv_obj_t* content) {
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    auto* big_icon_font = assets().load_font("Phosphor-Fill.ttf", 26);
    auto* bold = assets().load_standard_font(13);
    auto* regular = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    auto* small = assets().load_standard_font(11, app::StandardFontWeight::Regular);
    auto* pin_font = assets().load_standard_font(15);
    auto* dm = view_model().dark_mode_subject();

    lv_obj_set_style_pad_hor(content, 6, 0);
    lv_obj_set_style_pad_top(content, 3, 0);

    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        row.box = make_box(content);
        lv_obj_set_size(row.box, LV_PCT(100), 19);
        lv_obj_align(row.box, LV_ALIGN_TOP_LEFT, 0, static_cast<int32_t>(i) * 19);
        row.icon = make_label(row.box, icon_font, &lv_font_montserrat_12, kIconPrinter);
        lv_obj_align(row.icon, LV_ALIGN_LEFT_MID, 4, 0);
        row.name = make_label(row.box, bold, &lv_font_montserrat_12);
        single_line(row.name, 196);
        lv_obj_align(row.name, LV_ALIGN_LEFT_MID, 22, 0);
        reactive::bind_theme(row.name, dm, reactive::ThemeRole::Text);
        row.state = make_label(row.box, regular, &lv_font_montserrat_12);
        lv_obj_align(row.state, LV_ALIGN_RIGHT_MID, -4, 0);
    }

    // Shown instead of the rows when no printer is set up yet.
    empty_icon_ = make_label(content, big_icon_font, &lv_font_montserrat_20, kIconPrinter);
    lv_obj_align(empty_icon_, LV_ALIGN_TOP_LEFT, 4, 8);
    empty_label_ = make_label(content, bold, &lv_font_montserrat_14, "No printers yet");
    lv_obj_align(empty_label_, LV_ALIGN_TOP_LEFT, 40, 14);
    reactive::bind_theme(empty_label_, dm, reactive::ThemeRole::Text);

    hint_label_ = make_label(content, small, &lv_font_montserrat_10);
    single_line(hint_label_, 304);
    lv_obj_align(hint_label_, LV_ALIGN_TOP_LEFT, 4, 59);

    url_icon_ = make_label(content, icon_font, &lv_font_montserrat_12, kIconGlobe);
    lv_obj_align(url_icon_, LV_ALIGN_TOP_LEFT, 4, 80);
    url_label_ = make_label(content, bold, &lv_font_montserrat_14);
    single_line(url_label_, 200);
    lv_obj_align(url_label_, LV_ALIGN_TOP_LEFT, 22, 79);
    reactive::bind_theme(url_label_, dm, reactive::ThemeRole::Text);
    pin_label_ = make_label(content, pin_font, &lv_font_montserrat_14);
    lv_obj_align(pin_label_, LV_ALIGN_TOP_RIGHT, -4, 78);

    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void HomeScreen::render() {
    const auto& snap = view_model().snapshot();
    const auto& setup = snap.setup;
    const auto& printers = snap.printers;
    const auto colors = view::palette(view_model().is_dark_mode());
    const auto current = view_model().current_printer();

    size_t selected = 0;
    for (size_t i = 0; i < printers.size(); ++i) {
        if (printers[i].queue == current) {
            selected = i;
        }
    }
    size_t first = 0;
    if (printers.size() > kRows) {
        first = std::min(selected >= 1 ? selected - 1 : 0, printers.size() - kRows);
    }
    for (size_t i = 0; i < kRows; ++i) {
        auto& row = rows_[i];
        const size_t index = first + i;
        if (index >= printers.size()) {
            set_hidden(row.box, true);
            continue;
        }
        set_hidden(row.box, false);
        const auto& p = printers[index];
        const bool is_current = p.queue == current;
        style_row(row.box, is_current && printers.size() > 1, colors);

        const char* icon = kIconPrinter;
        lv_color_t color = colors.text_disabled;
        std::string state = pb::printer_state_name(p.status.state);
        if (!p.connected) {
            icon = kIconCross;
            color = colors.error;
            state = "Unplugged";
        }
        else if (p.status.state == pb::PrinterState::Idle) {
            color = colors.success;
        }
        else if (p.status.state == pb::PrinterState::Printing) {
            color = colors.warning;
        }
        else if (p.status.state == pb::PrinterState::Stopped) {
            icon = kIconCross;
            color = colors.error;
        }
        if (!p.status.jobs.empty()) {
            state += " (" + std::to_string(p.status.jobs.size()) + ")";
        }
        lv_label_set_text(row.icon, icon);
        lv_obj_set_style_text_color(row.icon, color, 0);
        lv_label_set_text(row.name, p.display_name().c_str());
        lv_label_set_text(row.state, state.c_str());
        lv_obj_set_style_text_color(row.state, color, 0);
    }

    const bool none = printers.empty();
    set_hidden(empty_icon_, !none);
    set_hidden(empty_label_, !none);
    lv_obj_set_style_text_color(empty_icon_, setup.detected.empty() ? colors.text_disabled : colors.warning, 0);
    lv_label_set_text(empty_label_, !setup.cups_installed ? "CUPS missing" : "No printers yet");

    // One hint line: what needs attention first.
    std::string hint;
    lv_color_t hint_color = colors.text_disabled;
    const auto pending = setup.pending();
    if (!setup.cups_installed) {
        hint = "Reinstall PrintBridge so CUPS installs";
        hint_color = colors.error;
    }
    else if (pending > 0) {
        for (const auto& d : setup.detected) {
            if (d.queue.empty() || d.choice_pending) {
                hint = (d.queue.empty() ? "New: " : "Update: ") + d.usb.display_name();
                break;
            }
        }
        hint += pending > 1 ? " (+" + std::to_string(pending - 1) + ")  -  press 8" : "  -  press 8 to set up";
        hint_color = colors.warning;
    }
    else if (none) {
        hint = "Plug a printer into USB, then press 8";
    }
    else {
        hint = std::string(setup.all_shared ? "AirPrint / IPP on" : "Sharing off - press 8") +
               (printers.size() > 1 ? "   F/X: choose printer" : "") + "   T: test page";
        hint_color = setup.all_shared ? colors.text_disabled : colors.warning;
    }
    lv_label_set_text(hint_label_, hint.c_str());
    lv_obj_set_style_text_color(hint_label_, hint_color, 0);

    const auto url = view_model().web_url();
    if (!snap.web_running) {
        lv_label_set_text(url_label_, ("Web off: " + snap.web_error).c_str());
    }
    else {
        lv_label_set_text(url_label_, url.empty() ? "No network (connect Wi-Fi)" : url.c_str());
    }
    lv_obj_set_style_text_color(url_icon_, colors.primary, 0);
    lv_label_set_text(pin_label_, ("PIN " + snap.pin).c_str());
    lv_obj_set_style_text_color(pin_label_, colors.primary, 0);
    set_hidden(pin_label_, !snap.web_running || url.empty());
}

void HomeScreen::changed_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<HomeScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

bool HomeScreen::key_cb(uint32_t key, void* user_data) {
    auto* self = static_cast<HomeScreen*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model();
    switch (key) {
        case LV_KEY_UP:
        case 'f':
        case 'F':
            vm.cycle_printer(-1);
            return true;
        case LV_KEY_DOWN:
        case 'x':
        case 'X':
            vm.cycle_printer(1);
            return true;
        case 't':
        case 'T':
            vm.print_test_page();
            return true;
        case 'd':
        case 'D':
            vm.toggle_dark_mode();
            return true;
        case 'r':
        case 'R':
            vm.refresh_status();
            return true;
        default:
            return false;  // 4-8 go to the nav bar
    }
}

} // namespace screen
