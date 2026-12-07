/*
 * SPDX-License-Identifier: MIT
 */

#include "home_screen.h"

#include "linux_input.h"
#include "screen_util.h"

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
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 26);
    auto* small_icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    auto* big = assets().load_standard_font(20);
    auto* regular = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    auto* bold = assets().load_standard_font(13);
    auto* pin_font = assets().load_standard_font(16);
    auto* dm = view_model().dark_mode_subject();

    lv_obj_set_style_pad_hor(content, 10, 0);
    lv_obj_set_style_pad_ver(content, 6, 0);

    // Row 1: status icon, state, job count
    auto* row1 = make_box(content);
    lv_obj_set_size(row1, LV_PCT(100), 30);
    lv_obj_align(row1, LV_ALIGN_TOP_LEFT, 0, 0);
    state_icon_ = make_label(row1, icon_font, &lv_font_montserrat_20, kIconPrinter);
    lv_obj_align(state_icon_, LV_ALIGN_LEFT_MID, 0, 0);
    state_label_ = make_label(row1, big, &lv_font_montserrat_20, "...");
    lv_obj_align(state_label_, LV_ALIGN_LEFT_MID, 34, 0);
    reactive::bind_theme(state_label_, dm, reactive::ThemeRole::Text);
    jobs_label_ = make_label(row1, regular, &lv_font_montserrat_12);
    lv_obj_align(jobs_label_, LV_ALIGN_RIGHT_MID, 0, 0);
    reactive::bind_theme(jobs_label_, dm, reactive::ThemeRole::Text);

    // Row 2: reason / hint
    reason_label_ = make_label(content, regular, &lv_font_montserrat_12);
    single_line(reason_label_, 300);
    lv_obj_align(reason_label_, LV_ALIGN_TOP_LEFT, 0, 32);

    // Row 3: web URL
    url_icon_ = make_label(content, small_icon_font, &lv_font_montserrat_12, kIconGlobe);
    lv_obj_align(url_icon_, LV_ALIGN_TOP_LEFT, 0, 55);
    url_label_ = make_label(content, bold, &lv_font_montserrat_14);
    single_line(url_label_, 280);
    lv_obj_align(url_label_, LV_ALIGN_TOP_LEFT, 20, 54);
    reactive::bind_theme(url_label_, dm, reactive::ThemeRole::Text);

    // Row 4: PIN and sharing state
    pin_label_ = make_label(content, pin_font, &lv_font_montserrat_16);
    lv_obj_align(pin_label_, LV_ALIGN_TOP_LEFT, 0, 76);
    share_label_ = make_label(content, regular, &lv_font_montserrat_12);
    lv_obj_align(share_label_, LV_ALIGN_TOP_RIGHT, 0, 80);

    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void HomeScreen::render() {
    const auto& snap = view_model().snapshot();
    const auto& setup = snap.setup;
    const auto colors = view::palette(view_model().is_dark_mode());

    const char* icon = kIconPrinter;
    lv_color_t icon_color = colors.text_disabled;
    std::string state = pb::printer_state_name(snap.queue.state);
    std::string reason = snap.queue.reason;

    if (!setup.complete()) {
        icon = kIconWarning;
        icon_color = colors.warning;
        state = !setup.cups_installed ? "CUPS missing" : "Setup needed";
        reason = setup.ppd.empty() ? "Upload Canon driver on the web page, then 8"
                                   : "Press 8 to finish setup";
    }
    else {
        switch (snap.queue.state) {
            case pb::PrinterState::Idle:
                icon_color = colors.success;
                break;
            case pb::PrinterState::Printing:
                icon_color = colors.warning;
                break;
            case pb::PrinterState::Stopped:
                icon = kIconCross;
                icon_color = colors.error;
                break;
            default:
                break;
        }
        if (!setup.usb.found) {
            reason = "Printer not detected on USB (check cable / power)";
            icon_color = colors.error;
        }
        else if (reason.empty()) {
            reason = setup.usb.product.empty() ? "Canon printer on USB" : setup.usb.product + " on USB";
        }
    }
    lv_label_set_text(state_icon_, icon);
    lv_obj_set_style_text_color(state_icon_, icon_color, 0);
    lv_label_set_text(state_label_, state.c_str());

    const auto jobs = snap.queue.jobs.size();
    lv_label_set_text(jobs_label_, jobs == 0 ? "No jobs" : (std::to_string(jobs) + (jobs == 1 ? " job" : " jobs")).c_str());

    lv_label_set_text(reason_label_, reason.c_str());
    lv_obj_set_style_text_color(reason_label_, colors.text_disabled, 0);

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

    lv_label_set_text(share_label_, snap.queue.shared ? "AirPrint / IPP: on" : "AirPrint / IPP: off");
    lv_obj_set_style_text_color(share_label_, snap.queue.shared ? colors.success : colors.text_disabled, 0);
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
    switch (key) {
        case 't':
        case 'T':
            self->view_model().print_test_page();
            return true;
        case 'd':
        case 'D':
            self->view_model().toggle_dark_mode();
            return true;
        case 'r':
        case 'R':
            self->view_model().refresh_status();
            return true;
        default:
            return false;  // 4-8 go to the nav bar
    }
}

} // namespace screen
