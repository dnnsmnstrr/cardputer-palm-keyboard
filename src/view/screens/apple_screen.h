/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"
#include "remapper_settings.h"

#include <map>
#include <string>
#include <vector>

namespace screen {

class AppleScreen : public BaseScreen {
public:
    AppleScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);
    ~AppleScreen() override;

private:
    void build_content(lv_obj_t* content) override;
    bool handle_key(uint32_t key, bool long_pressed) override;
    void handle_key_release(uint32_t key) override;
    void refresh();

    void start_calibration(bool append_mode);
    void stop_calibration(bool save_results);
    void begin_calib_key();
    void poll_calibration();
    void poll_bridge_state();
    bool save_calibrated_templates(std::string* error);
    void write_calib_cmd(const std::string& mode);
    static void calib_timer_cb(lv_timer_t* timer);

    model::RemapperSettings settings_;
    lv_obj_t* title_{nullptr};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* test_area_{nullptr};
    lv_obj_t* help_{nullptr};
    lv_timer_t* calib_timer_{nullptr};
    size_t index_{0};
    bool layer_fn_{false};
    bool layer_actions_{false};
    bool test_mode_{false};
    bool find_mode_{false};
    bool calib_mode_{false};
    bool calib_append_mode_{false};
    bool bridge_running_{false};
    bool saved_{false};
    bool palm_shift_latched_{false};
    bool palm_fn_latched_{false};
    int palm_state_seq_{-1};
    uint32_t test_event_count_{0};
    uint32_t calib_seq_{0};
    uint32_t calib_pause_until_{0};
    size_t calib_lines_read_{0};
    std::vector<std::vector<int>> calib_current_taps_;
    std::map<std::string, std::vector<std::vector<int>>> calib_results_;
    std::string calib_last_burst_;
    std::string calib_saved_key_;
    std::string last_key_name_;
    std::string status_;
};

} // namespace screen
