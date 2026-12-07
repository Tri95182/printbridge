/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_widget.h"
#include "base_viewmodel.h"
#include "icon_button.h"

#include <array>
#include <memory>

namespace app {
class AssetManager;
}

namespace view::widgets {

// Home page: five icon buttons over keys 4-8 (Exit, Files, Note, Queue, Setup).
// Other pages: a row of key hints for that page.
class NavBar : public BaseWidgets {
public:
    NavBar(lv_obj_t* parent, viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~NavBar() override;

    void build() override;

private:
    static constexpr size_t kMaxHints = 4;

    void create_icon_buttons();
    void create_shortcut_hints();
    void update();

    static void quit_cb(lv_event_t* event);
    static void files_cb(lv_event_t* event);
    static void note_cb(lv_event_t* event);
    static void queue_cb(lv_event_t* event);
    static void setup_cb(lv_event_t* event);
    static void update_cb(lv_observer_t* observer, lv_subject_t* subject);

    viewmodel::BaseViewModel& view_model_;
    app::AssetManager& assets_;
    std::array<std::unique_ptr<IconButton>, 5> icon_buttons_;
    std::array<lv_obj_t*, kMaxHints> hint_items_{};
    std::array<lv_obj_t*, kMaxHints> hint_keys_{};
    std::array<lv_obj_t*, kMaxHints> hint_labels_{};
    lv_font_t* icon_font_{nullptr};
    lv_obj_t* shortcut_bar_{nullptr};
    lv_observer_t* page_observer_{nullptr};
    lv_observer_t* theme_observer_{nullptr};
};

} // namespace view::widgets
