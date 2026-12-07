/*
 * SPDX-License-Identifier: MIT
 *
 * Small helpers shared by the PrintBridge screens.
 */

#pragma once

#include "asset_manager.h"
#include "bindings.h"
#include "theme.h"

#include "lvgl.h"

#include <cstdio>
#include <string>

namespace screen::util {

// Phosphor-Fill codepoints (verified against assets/fonts/Phosphor-Fill.ttf).
constexpr const char* kIconPrinter = "";
constexpr const char* kIconFolder = "";
constexpr const char* kIconNote = "";
constexpr const char* kIconList = "";
constexpr const char* kIconGear = "";
constexpr const char* kIconCheck = "";
constexpr const char* kIconCross = "";
constexpr const char* kIconWarning = "";
constexpr const char* kIconCircle = "";
constexpr const char* kIconPdf = "";
constexpr const char* kIconText = "";
constexpr const char* kIconImage = "";
constexpr const char* kIconFile = "";
constexpr const char* kIconGlobe = "";
constexpr const char* kIconLock = "";

inline lv_obj_t* make_box(lv_obj_t* parent) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

inline lv_obj_t* make_label(lv_obj_t* parent, const lv_font_t* font, const lv_font_t* fallback,
                            const char* text = "") {
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font ? font : fallback, 0);
    return label;
}

// Single line, truncated with "..." (LVGL only truncates when the height is fixed).
inline void single_line(lv_obj_t* label, int32_t width) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, width);
    lv_obj_set_height(label, lv_font_get_line_height(lv_obj_get_style_text_font(label, LV_PART_MAIN)));
}

inline void set_hidden(lv_obj_t* obj, bool hidden) {
    if (!obj) {
        return;
    }
    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

inline std::string human_size(long long bytes) {
    char buffer[32];
    if (bytes >= 1024LL * 1024) {
        std::snprintf(buffer, sizeof(buffer), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    else if (bytes >= 1024) {
        std::snprintf(buffer, sizeof(buffer), "%lld KB", bytes / 1024);
    }
    else {
        std::snprintf(buffer, sizeof(buffer), "%lld B", bytes);
    }
    return buffer;
}

inline const char* icon_for_file(const std::string& name) {
    const auto dot = name.rfind('.');
    std::string ext = dot == std::string::npos ? "" : name.substr(dot + 1);
    for (auto& c : ext) {
        c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    if (ext == "pdf") return kIconPdf;
    if (ext == "txt" || ext == "ps") return kIconText;
    if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "gif" || ext == "bmp" || ext == "tif" ||
        ext == "tiff")
        return kIconImage;
    return kIconFile;
}

// Paints a list row as selected/unselected using the current palette.
inline void style_row(lv_obj_t* row, bool selected, const view::ThemePalette& colors) {
    lv_obj_set_style_radius(row, 4, 0);
    lv_obj_set_style_bg_color(row, colors.primary, 0);
    lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
}

} // namespace screen::util
