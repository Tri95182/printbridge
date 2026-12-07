/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

namespace screen {

// Printer status, web address + PIN, and sharing state. Keys 4-8 open the other pages.
class HomeScreen : public BaseScreen {
public:
    HomeScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~HomeScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    lv_obj_t* state_icon_{nullptr};
    lv_obj_t* state_label_{nullptr};
    lv_obj_t* jobs_label_{nullptr};
    lv_obj_t* reason_label_{nullptr};
    lv_obj_t* url_icon_{nullptr};
    lv_obj_t* url_label_{nullptr};
    lv_obj_t* pin_label_{nullptr};
    lv_obj_t* share_label_{nullptr};
};

} // namespace screen
