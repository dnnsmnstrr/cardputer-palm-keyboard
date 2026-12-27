#pragma once

#include "lvgl.h"

#include <cstddef>
#include <cstdint>

namespace platform {

constexpr size_t kNavKeyCount = 5;
constexpr uint32_t kSpecialKeyBase = 0x200000U;
constexpr uint32_t kKeyPrintScreen = kSpecialKeyBase | 18U;
constexpr uint32_t kKeyHelp = kSpecialKeyBase | 19U;
constexpr uint32_t kKeyDelete = kSpecialKeyBase | 20U;
constexpr uint32_t kKeyHome = kSpecialKeyBase | 21U;
constexpr uint32_t kKeyEnd = kSpecialKeyBase | 22U;
constexpr uint32_t kKeyPageUp = kSpecialKeyBase | 23U;
constexpr uint32_t kKeyPageDown = kSpecialKeyBase | 24U;
constexpr uint32_t kKeyShift = kSpecialKeyBase | 25U;
constexpr uint32_t kKeyCtrl = kSpecialKeyBase | 26U;
constexpr uint32_t kKeyAlt = kSpecialKeyBase | 27U;
constexpr uint32_t kKeyMeta = kSpecialKeyBase | 28U;
constexpr uint32_t kKeyCapsLock = kSpecialKeyBase | 29U;
constexpr uint32_t kKeyFn = kSpecialKeyBase | 30U;

using KeyReleaseListener = void (*)(uint32_t key, const char* key_name, void* user_data);
using GlobalKeyListener = bool (*)(uint32_t key,
                                   const char* key_name,
                                   bool long_pressed,
                                   void* user_data);

struct ModifierState {
    bool shift{false};
    bool ctrl{false};
    bool alt{false};
    bool meta{false};
    bool caps_lock{false};
    bool fn{false};
};

void init_key_input(lv_display_t* display);
void reopen_key_input();
void attach_key_router(lv_indev_t* indev);
void set_nav_shortcut_mode(bool enabled);
void register_nav_button(size_t index, lv_obj_t* button);
void unregister_nav_button(size_t index, lv_obj_t* button);
void set_key_release_listener(KeyReleaseListener listener, void* user_data);
void clear_key_release_listener(KeyReleaseListener listener, void* user_data);
void set_global_key_listener(GlobalKeyListener listener, void* user_data);
void clear_global_key_listener(GlobalKeyListener listener, void* user_data);
ModifierState current_modifiers();
const char* describe_key(uint32_t key);

} // namespace platform
