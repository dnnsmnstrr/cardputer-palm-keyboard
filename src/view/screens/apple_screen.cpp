#include "apple_screen.h"

#include "remapper_settings.h"
#include "asset_manager.h"
#include "bindings.h"
#include "linux_input.h"

#include <algorithm>
#include <string>
#include <vector>

namespace screen {

AppleScreen::AppleScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    settings_.load();
    init();
}

void AppleScreen::build_content(lv_obj_t* content) {
    lv_obj_set_style_pad_all(content, 5, 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, 3, 0);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);

    title_ = lv_label_create(content);
    detail_ = lv_label_create(content);
    test_area_ = lv_textarea_create(content);
    help_ = lv_label_create(content);
    const lv_font_t* title_font = assets().load_standard_font(16);
    const lv_font_t* body_font = assets().load_standard_font(14, app::StandardFontWeight::Regular);
    const lv_font_t* help_font = assets().load_standard_font(12, app::StandardFontWeight::Regular);
    lv_obj_set_style_text_font(title_, title_font ? title_font : &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_font(detail_, body_font ? body_font : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_font(test_area_, body_font ? body_font : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_font(help_, help_font ? help_font : &lv_font_montserrat_12, 0);
    lv_obj_set_width(title_, LV_PCT(100));
    lv_obj_set_width(detail_, LV_PCT(100));
    lv_obj_set_size(test_area_, LV_PCT(100), 62);
    lv_obj_set_width(help_, LV_PCT(100));
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(detail_, LV_LABEL_LONG_DOT);
    lv_textarea_set_placeholder_text(test_area_, "Press any key to test...");
    lv_textarea_set_max_length(test_area_, 256);
    lv_obj_set_style_pad_all(test_area_, 4, 0);
    lv_obj_add_state(test_area_, LV_STATE_FOCUSED);
    lv_obj_add_flag(test_area_, LV_OBJ_FLAG_HIDDEN);
    reactive::bind_theme(title_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(detail_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(help_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    refresh();
}

bool AppleScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    if (test_mode_) {
        if (key == LV_KEY_ESC) {
            test_mode_ = false;
            refresh();
            return true;
        }
        ++test_event_count_;
        last_key_name_ = platform::describe_key(key);
        if (test_area_) {
            if (key == LV_KEY_BACKSPACE) {
                lv_textarea_delete_char(test_area_);
            } else if (key == platform::kKeyDelete) {
                lv_textarea_delete_char_forward(test_area_);
            } else if (key == LV_KEY_LEFT) {
                lv_textarea_cursor_left(test_area_);
            } else if (key == LV_KEY_RIGHT) {
                lv_textarea_cursor_right(test_area_);
            } else if (key == LV_KEY_UP) {
                lv_textarea_cursor_up(test_area_);
            } else if (key == LV_KEY_DOWN) {
                lv_textarea_cursor_down(test_area_);
            } else if (key == LV_KEY_ENTER || key == '\n') {
                lv_textarea_add_char(test_area_, '\n');
            } else if (key == '\t') {
                lv_textarea_add_text(test_area_, "  ");
            } else if (key >= 32 && key <= 126) {
                lv_textarea_add_char(test_area_, static_cast<char>(key));
            }
        }
        refresh();
        return true;
    }

    if (key == 't') {
        test_mode_ = true;
        refresh();
        return true;
    }
    if (key == LV_KEY_UP || key == 'w') {
        index_ = (index_ + settings_.key_order.size() - 1) % settings_.key_order.size();
    } else if (key == LV_KEY_DOWN || key == 's') {
        index_ = (index_ + 1) % settings_.key_order.size();
    } else if (key == '\t') {
        layer_actions_ = false;
        layer_fn_ = !layer_fn_;
    } else if (key == 'x') {
        layer_actions_ = !layer_actions_;
    } else if (key == LV_KEY_ENTER || key == '\n' || key == 'e') {
        std::string error;
        saved_ = settings_.save(&error);
        status_ = saved_ ? "Saved keymap" : "Save failed: " + error;
    } else if (key == LV_KEY_LEFT || key == 'a' || key == LV_KEY_RIGHT || key == 'd') {
        const auto& label = settings_.key_order[index_];
        auto& table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
        auto& value = table[label];
        static const std::vector<std::string> choices = {
            "", "KEY_A", "KEY_B", "KEY_C", "KEY_D", "KEY_E", "KEY_F", "KEY_G", "KEY_H", "KEY_I",
            "KEY_J", "KEY_K", "KEY_L", "KEY_M", "KEY_N", "KEY_O", "KEY_P", "KEY_Q", "KEY_R", "KEY_S",
            "KEY_T", "KEY_U", "KEY_V", "KEY_W", "KEY_X", "KEY_Y", "KEY_Z", "KEY_1", "KEY_2", "KEY_3",
            "KEY_4", "KEY_5", "KEY_6", "KEY_7", "KEY_8", "KEY_9", "KEY_0", "KEY_SPACE", "KEY_ENTER",
            "KEY_TAB", "KEY_BACKSPACE", "KEY_LEFT", "KEY_DOWN", "KEY_UP", "KEY_RIGHT", "KEY_HOME", "KEY_END",
            "KEY_PAGEUP", "KEY_PAGEDOWN", "KEY_DELETE", "KEY_EQUAL", "KEY_RIGHTBRACE", "KEY_MINUS", "KEY_COMMA", "KEY_DOT",
            "chord:KEY_LEFTCTRL+KEY_C", "chord:KEY_LEFTCTRL+KEY_V", "chord:KEY_LEFTCTRL+KEY_X",
            "chord:KEY_LEFTCTRL+KEY_Z", "chord:KEY_LEFTMETA+KEY_E", "chord:KEY_LEFTMETA+KEY_SPACE"
        };
        auto it = std::find(choices.begin(), choices.end(), value);
        if (key == LV_KEY_LEFT || key == 'a') {
            if (it == choices.begin() || it == choices.end()) value = choices.back();
            else value = *(it - 1);
        } else {
            value = (it == choices.end() || it + 1 == choices.end()) ? choices.front() : *(it + 1);
        }
    } else if (key == 'm') {
        settings_.shift_mode = settings_.shift_mode == "oneshot" ? "toggle" : "oneshot";
    } else if (key == 'f') {
        settings_.fn_mode = settings_.fn_mode == "oneshot" ? "toggle" : "oneshot";
    } else if (key == 'r') {
        settings_.load();
        status_ = "Reloaded config";
    } else {
        return false;
    }
    refresh();
    return true;
}

void AppleScreen::refresh() {
    if (!title_ || settings_.key_order.empty()) return;
    if (test_mode_) {
        lv_obj_remove_flag(test_area_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(title_, "TEST INPUT  (ESC back)");
        if (test_event_count_ == 0) {
            lv_label_set_text(detail_, "Last: (waiting for input)");
        } else {
            lv_label_set_text_fmt(detail_, "Last: %s  (#%u)",
                                  last_key_name_.c_str(),
                                  static_cast<unsigned>(test_event_count_));
        }
        lv_label_set_text(help_, "Type to test  Arrows move cursor  ESC back");
        return;
    }

    lv_obj_add_flag(test_area_, LV_OBJ_FLAG_HIDDEN);
    const auto& label = settings_.key_order[index_];
    const auto& table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
    const auto found = table.find(label);
    const std::string value = found == table.end() ? "" : found->second;
    lv_label_set_text_fmt(title_, "%s  %s  [%u/%u]", layer_actions_ ? "ACTION" : (layer_fn_ ? "FN" : "BASE"), label.c_str(),
                          static_cast<unsigned>(index_ + 1), static_cast<unsigned>(settings_.key_order.size()));
    lv_label_set_text_fmt(detail_, "Emits: %s", value.empty() ? "(disabled)" : value.c_str());
    const std::string modes = "Shift " + settings_.shift_mode + " / Fn " + settings_.fn_mode + "\nTab layer  arrows browse/edit  Enter save  T test";
    lv_label_set_text(help_, (status_.empty() ? modes : status_).c_str());
}

} // namespace screen
