/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

#include <array>

namespace screen {

// Jobs waiting in CUPS (from this app, the web page, phones and PCs).
// F/X select, Backspace cancels the selected job.
class QueueScreen : public BaseScreen {
public:
    QueueScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~QueueScreen() override;

private:
    static constexpr size_t kRows = 4;

    struct Row {
        lv_obj_t* box{nullptr};
        lv_obj_t* title{nullptr};
        lv_obj_t* meta{nullptr};
    };

    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    lv_obj_t* header_{nullptr};
    lv_obj_t* empty_{nullptr};
    std::array<Row, kRows> rows_{};
};

} // namespace screen
