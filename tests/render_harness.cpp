// Headless renderer: runs the real screens/viewmodel against fake CUPS tools, feeds key
// presses through the same key router as the device, and dumps 320x170 frames as PPM.
// Used to check layouts and to produce store screenshots. Not part of the app package.

#include "asset_manager.h"
#include "base_viewmodel.h"
#include "linux_input.h"
#include "screen_manager.h"
#include "theme.h"

#include "lvgl.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <thread>
#include <utility>

namespace {

constexpr int W = 320;
constexpr int H = 170;
uint32_t frame[W * H];
uint32_t draw_buf[W * H];
std::deque<std::pair<uint32_t, bool>> key_queue;
std::pair<uint32_t, bool> last_key{0, false};

uint32_t tick_ms() {
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - start).count());
}

void flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
    const auto* src = reinterpret_cast<const uint32_t*>(px);
    for (int y = area->y1; y <= area->y2; ++y) {
        for (int x = area->x1; x <= area->x2; ++x) {
            frame[y * W + x] = *src++;
        }
    }
    lv_display_flush_ready(disp);
}

void keypad_read(lv_indev_t*, lv_indev_data_t* data) {
    if (!key_queue.empty()) {
        last_key = key_queue.front();
        key_queue.pop_front();
        data->continue_reading = !key_queue.empty();
    }
    data->key = last_key.first;
    data->state = last_key.second ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void pump(int ms) {
    const auto end = tick_ms() + static_cast<uint32_t>(ms);
    while (tick_ms() < end) {
        lv_timer_handler();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void press(uint32_t key) {
    key_queue.push_back({key, true});
    pump(40);
    key_queue.push_back({key, false});
    pump(40);
}

void type(const std::string& text) {
    for (char c : text) {
        press(static_cast<uint32_t>(static_cast<unsigned char>(c)));
    }
}

void save(const std::string& name) {
    pump(300);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(nullptr);
    const std::string path = std::string(std::getenv("SHOT_DIR")) + "/" + name + ".ppm";
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; ++i) {
        const uint32_t p = frame[i];
        const unsigned char rgb[3] = {static_cast<unsigned char>((p >> 16) & 0xFF),
                                      static_cast<unsigned char>((p >> 8) & 0xFF),
                                      static_cast<unsigned char>(p & 0xFF)};
        std::fwrite(rgb, 1, 3, f);
    }
    std::fclose(f);
    std::printf("saved %s\n", path.c_str());
}

viewmodel::BaseViewModel* g_vm = nullptr;

bool global_keys(uint32_t key, const char*, bool long_pressed, void*) {
    if (key == LV_KEY_ESC && !long_pressed && g_vm) {
        g_vm->show_home_page();
        return true;
    }
    return false;
}

void run_cmd(const std::string& cmd) {
    if (std::system(cmd.c_str()) != 0) {
        std::printf("cmd failed: %s\n", cmd.c_str());
    }
}

} // namespace

int main() {
    const std::string state = std::getenv("PB_FAKE_STATE");
    lv_init();
    lv_tick_set_cb(tick_ms);

    auto* display = lv_display_create(W, H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, draw_buf, nullptr, sizeof(draw_buf), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush_cb);

    auto* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(indev, keypad_read);
    lv_indev_set_display(indev, display);
    platform::attach_key_router(indev);

    app::AssetManager assets;
    viewmodel::BaseViewModel vm;
    g_vm = &vm;
    const bool dark = std::getenv("DARK") != nullptr;
    vm.set_dark_mode(dark);
    auto* font = assets.load_standard_font(14);
    view::apply_lvgl_theme(display, dark, font ? font : LV_FONT_DEFAULT);
    platform::set_global_key_listener(global_keys, nullptr);

    vm.start_services();
    app::ScreenManager screens(vm, assets);
    screens.start();
    pump(1500);
    const std::string p = dark ? "dark_" : "";

    // 1. Fresh install: a Canon and a Brother plugged in, nothing set up yet.
    save(p + "01_home_new_printers");
    press('8');
    pump(600);
    save(p + "02_setup_checklist");
    press(LV_KEY_ENTER);
    type("secret");
    save(p + "03_setup_password");
    press(LV_KEY_ENTER);
    pump(3000);
    save(p + "04_setup_done_log");
    press('l');
    save(p + "05_setup_complete");
    press(LV_KEY_ESC);
    pump(1500);
    save(p + "06_home_two_printers");
    press('x');
    pump(1200);
    save(p + "06b_home_switched");
    press('f');
    pump(1200);

    // Files
    press('5');
    pump(500);
    press('x');
    press('c');
    save(p + "07_files");
    press(LV_KEY_ENTER);
    pump(1500);
    press(LV_KEY_ESC);

    // Note
    press('6');
    pump(400);
    type("Shopping list");
    press(LV_KEY_ENTER);
    type("- milk, eggs, coffee");
    press(LV_KEY_ENTER);
    type("- printer paper :)");
    save(p + "09_note");
    press(LV_KEY_NEXT);
    pump(1500);
    press(LV_KEY_ESC);

    // Queue: add a job from a phone on the Brother.
    run_cmd("echo '1st     anonymous 77      IMG_2041.jpg                    845211 bytes' >> " + state +
            "/queues/Brother_HL-2240_series/jobs");
    vm.refresh_status();
    pump(1200);
    press('7');
    pump(800);
    press('x');
    save(p + "10_queue");
    press(LV_KEY_ESC);
    pump(800);
    save(p + "11_home_printing");

    vm.stop_services();
    std::printf("RENDER_OK\n");
    return 0;
}
