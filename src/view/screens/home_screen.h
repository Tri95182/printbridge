/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

// Printers and their state, the web address + PIN, and sharing state.
// F/X pick the printer to print to; keys 4-8 open the other pages.
class HomeScreen : public BaseScreen {
public:
    HomeScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~HomeScreen() override;

private:
    static constexpr size_t kRows = 3;

    struct Row {
        lv_obj_t* box{nullptr};
        lv_obj_t* icon{nullptr};
        lv_obj_t* name{nullptr};
        lv_obj_t* state{nullptr};
    };

    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    std::array<Row, kRows> rows_{};
    lv_obj_t* empty_icon_{nullptr};
    lv_obj_t* empty_label_{nullptr};
    lv_obj_t* hint_label_{nullptr};
    lv_obj_t* url_icon_{nullptr};
    lv_obj_t* url_label_{nullptr};
    lv_obj_t* pin_label_{nullptr};
};

} // namespace screen
