/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"

namespace screen {

// Type a note on the Cardputer keyboard and print it. Enter = new line, TAB = print,
// fn+Backspace (Delete) = clear.
class NoteScreen : public BaseScreen {
public:
    NoteScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~NoteScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    void render();
    static void changed_cb(lv_observer_t* observer, lv_subject_t* subject);
    static bool key_cb(uint32_t key, void* user_data);

    lv_obj_t* scroller_{nullptr};
    lv_obj_t* text_{nullptr};
    lv_obj_t* count_{nullptr};
};

} // namespace screen
