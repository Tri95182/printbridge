/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

// One-time setup checklist. Enter asks for the device password, then installs the
// uploaded Canon driver (if needed), creates the CUPS queue and turns on sharing.
class SetupScreen : public BaseScreen {
public:
    SetupScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~SetupScreen() override;

private:
    static constexpr size_t kSteps = 5;
    static constexpr size_t kLogLines = 6;

    struct Step {
        lv_obj_t* icon{nullptr};
        lv_obj_t* text{nullptr};
    };

    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    lv_obj_t* steps_box_{nullptr};
    lv_obj_t* log_box_{nullptr};
    lv_obj_t* hint_{nullptr};
    lv_obj_t* password_box_{nullptr};
    lv_obj_t* password_text_{nullptr};
    std::array<Step, kSteps> steps_{};
    std::array<lv_obj_t*, kLogLines> log_lines_{};
    bool show_log_{false};
};

} // namespace screen
