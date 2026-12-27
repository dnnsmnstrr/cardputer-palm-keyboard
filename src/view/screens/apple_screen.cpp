#include "apple_screen.h"

#include "remapper_settings.h"
#include "asset_manager.h"
#include "bindings.h"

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
    help_ = lv_label_create(content);
    lv_obj_set_style_text_font(title_, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_font(detail_, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_font(help_, &lv_font_montserrat_12, 0);
    lv_obj_set_width(title_, LV_PCT(100));
    lv_obj_set_width(detail_, LV_PCT(100));
    lv_obj_set_width(help_, LV_PCT(100));
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(detail_, LV_LABEL_LONG_DOT);
    reactive::bind_theme(title_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(detail_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(help_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    refresh();
}

bool AppleScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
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
    const auto& label = settings_.key_order[index_];
    const auto& table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
    const auto found = table.find(label);
    const std::string value = found == table.end() ? "" : found->second;
    lv_label_set_text_fmt(title_, "%s  %s  [%u/%u]", layer_actions_ ? "ACTION" : (layer_fn_ ? "FN" : "BASE"), label.c_str(),
                          static_cast<unsigned>(index_ + 1), static_cast<unsigned>(settings_.key_order.size()));
    lv_label_set_text_fmt(detail_, "Emits: %s", value.empty() ? "(disabled)" : value.c_str());
    const std::string modes = "Shift " + settings_.shift_mode + " / Fn " + settings_.fn_mode + "\nTab layer  arrows browse/edit  Enter save  X action";
    lv_label_set_text(help_, (status_.empty() ? modes : status_).c_str());
}

} // namespace screen
