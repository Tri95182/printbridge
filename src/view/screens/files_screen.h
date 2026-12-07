/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

// Lists printable files from ~/Print, ~/Documents, ~/Downloads and ~/Pictures.
// F/X or Up/Down select, Z/C or Left/Right change copies, Enter prints.
class FilesScreen : public BaseScreen {
public:
    FilesScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~FilesScreen() override;

private:
    static constexpr size_t kRows = 5;

    struct Row {
        lv_obj_t* box{nullptr};
        lv_obj_t* icon{nullptr};
        lv_obj_t* name{nullptr};
        lv_obj_t* meta{nullptr};
    };

    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    lv_obj_t* header_{nullptr};
    lv_obj_t* counter_{nullptr};
    lv_obj_t* empty_{nullptr};
    std::array<Row, kRows> rows_{};
};

} // namespace screen
