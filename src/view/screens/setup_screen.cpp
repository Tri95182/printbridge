/*
 * SPDX-License-Identifier: MIT
 */

#include "setup_screen.h"

#include "linux_input.h"
#include "screen_util.h"

#include <cstdlib>
#include <vector>

namespace screen {
using namespace util;

SetupScreen::SetupScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    init();
    platform::set_screen_key_listener(key_cb, this);
}

SetupScreen::~SetupScreen() {
    platform::clear_screen_key_listener(key_cb, this);
}

void SetupScreen::build_content(lv_obj_t* content) {
    auto* icon_font = assets().load_font("Phosphor-Fill.ttf", 14);
    auto* regular = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    auto* small = assets().load_standard_font(11, app::StandardFontWeight::Regular);
    auto* bold = assets().load_standard_font(13);
    auto* dm = view_model().dark_mode_subject();

    lv_obj_set_style_pad_hor(content, 8, 0);
    lv_obj_set_style_pad_top(content, 3, 0);

    steps_box_ = make_box(content);
    lv_obj_set_size(steps_box_, LV_PCT(100), 90);
    lv_obj_align(steps_box_, LV_ALIGN_TOP_LEFT, 0, 0);
    for (size_t i = 0; i < kSteps; ++i) {
        auto& step = steps_[i];
        const auto y = static_cast<int32_t>(i) * 18;
        step.icon = make_label(steps_box_, icon_font, &lv_font_montserrat_12, kIconCircle);
        lv_obj_align(step.icon, LV_ALIGN_TOP_LEFT, 0, y + 1);
        step.text = make_label(steps_box_, regular, &lv_font_montserrat_12);
        single_line(step.text, 282);
        lv_obj_align(step.text, LV_ALIGN_TOP_LEFT, 20, y);
        reactive::bind_theme(step.text, dm, reactive::ThemeRole::Text);
    }

    log_box_ = make_box(content);
    lv_obj_set_size(log_box_, LV_PCT(100), 90);
    lv_obj_align(log_box_, LV_ALIGN_TOP_LEFT, 0, 0);
    for (size_t i = 0; i < kLogLines; ++i) {
        log_lines_[i] = make_label(log_box_, small, &lv_font_montserrat_10);
        single_line(log_lines_[i], 302);
        lv_obj_align(log_lines_[i], LV_ALIGN_TOP_LEFT, 0, static_cast<int32_t>(i) * 15);
        reactive::bind_theme(log_lines_[i], dm, reactive::ThemeRole::Text);
    }

    hint_ = make_label(content, small, &lv_font_montserrat_10);
    single_line(hint_, 302);
    lv_obj_align(hint_, LV_ALIGN_TOP_LEFT, 0, 92);

    // Password prompt overlay
    password_box_ = make_box(content);
    lv_obj_set_size(password_box_, 260, 70);
    lv_obj_center(password_box_);
    lv_obj_set_style_radius(password_box_, 6, 0);
    lv_obj_set_style_border_width(password_box_, 1, 0);
    lv_obj_set_style_bg_opa(password_box_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(password_box_, 8, 0);
    auto* prompt = make_label(password_box_, regular, &lv_font_montserrat_12);
    const char* user = std::getenv("USER");
    lv_label_set_text_fmt(prompt, "Device password for %s", user && user[0] ? user : "this user");
    lv_obj_align(prompt, LV_ALIGN_TOP_LEFT, 0, 0);
    reactive::bind_theme(prompt, dm, reactive::ThemeRole::Text);
    password_text_ = make_label(password_box_, bold, &lv_font_montserrat_14);
    lv_obj_align(password_text_, LV_ALIGN_LEFT_MID, 0, 2);
    reactive::bind_theme(password_text_, dm, reactive::ThemeRole::Text);
    auto* keys = make_label(password_box_, small, &lv_font_montserrat_10, "ENTER run setup    ESC back");
    lv_obj_align(keys, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    reactive::bind_theme(keys, dm, reactive::ThemeRole::Text);

    reactive::observe_obj(content, view_model().status_subject(), changed_cb, this);
    reactive::observe_obj(content, view_model().setup_subject(), changed_cb, this);
    reactive::observe_obj(content, dm, changed_cb, this);
    render();
}

void SetupScreen::render() {
    const auto& snap = view_model().snapshot();
    const auto& s = snap.setup;
    const auto colors = view::palette(view_model().is_dark_mode());

    struct Line {
        bool ok;
        bool warn;
        std::string text;
    };
    std::vector<Line> lines;
    lines.push_back({s.cups_installed, false, s.cups_installed ? "CUPS print system installed" : "CUPS missing (reinstall app)"});
    if (s.detected.empty()) {
        lines.push_back({false, false, "No USB printer found (plug in, power on)"});
    }
    const size_t max_printers = kSteps - 2;
    for (size_t i = 0; i < s.detected.size(); ++i) {
        if (i + 1 == max_printers && s.detected.size() > max_printers) {
            lines.push_back({false, true, "+" + std::to_string(s.detected.size() - i) + " more printers"});
            break;
        }
        const auto& d = s.detected[i];
        const auto name = d.usb.display_name();
        if (d.queue.empty()) {
            lines.push_back({false, false, name + ": new"});
        }
        else if (d.choice_pending) {
            lines.push_back({false, true, name + ": needs update"});
        }
        else {
            lines.push_back({true, false, name + ": ready"});
        }
    }
    const bool any_queue = !snap.printers.empty();
    lines.push_back({s.all_shared && any_queue, false,
                     s.all_shared && any_queue ? "Shared: AirPrint / IPP on" : "Network sharing off"});
    for (size_t i = 0; i < kSteps; ++i) {
        const bool used = i < lines.size();
        set_hidden(steps_[i].icon, !used);
        set_hidden(steps_[i].text, !used);
        if (!used) {
            continue;
        }
        const auto& line = lines[i];
        lv_label_set_text(steps_[i].icon, line.ok ? kIconCheck : (line.warn ? kIconWarning : kIconCircle));
        lv_obj_set_style_text_color(steps_[i].icon,
                                    line.ok ? colors.success : (line.warn ? colors.warning : colors.text_disabled), 0);
        lv_label_set_text(steps_[i].text, line.text.c_str());
    }

    const bool has_log = !snap.setup_log.empty();
    const bool log_view = snap.setup_running || (has_log && show_log_);
    set_hidden(steps_box_, log_view);
    set_hidden(log_box_, !log_view);
    const size_t start = snap.setup_log.size() > kLogLines ? snap.setup_log.size() - kLogLines : 0;
    for (size_t i = 0; i < kLogLines; ++i) {
        const size_t index = start + i;
        lv_label_set_text(log_lines_[i], index < snap.setup_log.size() ? snap.setup_log[index].c_str() : "");
    }

    std::string hint;
    const auto pending = s.pending();
    if (snap.setup_running) {
        hint = "Working... (driver installs can take a few minutes)";
    }
    else if (s.detected.empty()) {
        hint = "Plug in a printer, then ENTER" + std::string(has_log ? "   L log" : "");
    }
    else if (pending > 0) {
        hint = "ENTER set up " + std::to_string(pending) + " printer" + (pending == 1 ? "" : "s") +
               std::string(has_log ? "   L log" : "");
    }
    else if (s.complete()) {
        hint = "Ready.  T test page   ENTER re-run" + std::string(has_log ? "   L log" : "");
    }
    else {
        hint = "ENTER run setup" + std::string(has_log ? "   L log" : "");
    }
    lv_label_set_text(hint_, hint.c_str());
    lv_obj_set_style_text_color(hint_, colors.primary, 0);

    const auto& model = view_model().model();
    set_hidden(password_box_, !model.password_mode());
    lv_obj_set_style_bg_color(password_box_, colors.surface, 0);
    lv_obj_set_style_border_color(password_box_, colors.primary, 0);
    std::string dots;
    for (size_t i = 0; i < model.password().size() && i < 24; ++i) {
        dots += "*";
    }
    lv_label_set_text(password_text_, (dots + "_").c_str());
}

void SetupScreen::changed_cb(lv_observer_t* observer, lv_subject_t*) {
    auto* self = static_cast<SetupScreen*>(lv_observer_get_user_data(observer));
    if (self) {
        self->render();
    }
}

bool SetupScreen::key_cb(uint32_t key, void* user_data) {
    auto* self = static_cast<SetupScreen*>(user_data);
    if (!self) {
        return false;
    }
    auto& vm = self->view_model();
    if (vm.model().password_mode()) {
        if (key == LV_KEY_ENTER) {
            vm.submit_password();
            self->show_log_ = true;
        }
        else if (key == LV_KEY_BACKSPACE) {
            vm.password_backspace();
        }
        else if (key >= 32 && key < 127) {
            vm.password_type(static_cast<char>(key));
        }
        return true;
    }
    switch (key) {
        case LV_KEY_ENTER:
            vm.begin_password();
            return true;
        case 't':
        case 'T':
            vm.print_test_page();
            return true;
        case 'l':
        case 'L':
            self->show_log_ = !self->show_log_;
            self->render();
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
