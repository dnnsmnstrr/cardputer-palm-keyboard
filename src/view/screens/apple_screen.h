/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "base_screen.h"
#include "remapper_settings.h"

namespace screen {

class AppleScreen : public BaseScreen {
public:
    AppleScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets);

private:
    void build_content(lv_obj_t* content) override;
    bool handle_key(uint32_t key, bool long_pressed) override;
    void refresh();
    model::RemapperSettings settings_;
    lv_obj_t* title_{nullptr};
    lv_obj_t* detail_{nullptr};
    lv_obj_t* help_{nullptr};
    size_t index_{0};
    bool layer_fn_{false};
    bool layer_actions_{false};
    bool saved_{false};
    std::string status_;
};

} // namespace screen
