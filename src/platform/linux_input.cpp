#include "linux_input.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if !USE_DESKTOP
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#ifndef APP_KEY_INPUT_DEVICE
#define APP_KEY_INPUT_DEVICE ""
#endif

namespace platform {
namespace {

std::array<lv_obj_t*, kNavKeyCount> nav_buttons{};
uint32_t last_key = 0;
bool last_key_pressed = false;
bool nav_shortcut_mode = false;
uint32_t pressed_key = 0;
uint32_t press_started_at = 0;
bool long_press_sent = false;
bool pressed_key_consumed = false;
lv_timer_t* long_press_timer = nullptr;
KeyReleaseListener key_release_listener = nullptr;
void* key_release_listener_user_data = nullptr;
GlobalKeyListener global_key_listener = nullptr;
void* global_key_listener_user_data = nullptr;
ModifierState active_modifiers{};

constexpr uint32_t kLongPressMs = 700;

#if !USE_DESKTOP
struct EvdevKeypad {
    int fd{-1};
    std::string path;
    lv_indev_state_t state{LV_INDEV_STATE_RELEASED};
    uint32_t key{0};
    bool router_event_pending{false};
    uint32_t router_key{0};
    bool router_pressed{false};
    bool shift_left{false};
    bool shift_right{false};
    bool ctrl_left{false};
    bool ctrl_right{false};
    bool alt_left{false};
    bool alt_right{false};
    bool meta_left{false};
    bool meta_right{false};
    bool caps_lock{false};
    bool fn{false};
};

EvdevKeypad* primary_keypad = nullptr;
#endif

size_t nav_key_to_index(uint32_t key) {
    if (nav_shortcut_mode) {
        switch (key) {
            case LV_KEY_ESC:
                return 4;
            case 'z':
            case 'Z':
            case LV_KEY_LEFT:
                return 1;
            case 'c':
            case 'C':
            case LV_KEY_RIGHT:
                return 3;
            default:
                return kNavKeyCount;
        }
    }

    switch (key) {
        case '4':
        case LV_KEY_ESC:
            return 0;
        case '5':
            return 1;
        case '6':
            return 2;
        case '7':
            return 3;
        case '8':
            return 4;
        default:
            return kNavKeyCount;
    }
}

void dispatch_nav_key(uint32_t key) {
    const auto index = nav_key_to_index(key);
    if (index >= nav_buttons.size()) {
        return;
    }

    auto* button = nav_buttons[index];
    if (!button || !lv_obj_is_valid(button) || !lv_obj_has_flag(button, LV_OBJ_FLAG_CLICKABLE)) {
        return;
    }

    lv_obj_send_event(button, LV_EVENT_CLICKED, nullptr);
}

bool emit_global_key(uint32_t key, bool long_pressed) {
    return global_key_listener &&
           global_key_listener(key, describe_key(key), long_pressed, global_key_listener_user_data);
}

void long_press_timer_cb(lv_timer_t*) {
    if (!pressed_key || long_press_sent || lv_tick_elaps(press_started_at) < kLongPressMs) {
        return;
    }

    long_press_sent = true;
    if (emit_global_key(pressed_key, true)) {
        pressed_key_consumed = true;
    }
}

void ensure_long_press_timer() {
    if (!long_press_timer) {
        long_press_timer = lv_timer_create(long_press_timer_cb, 40, nullptr);
    }
    if (long_press_timer) {
        lv_timer_resume(long_press_timer);
        lv_timer_reset(long_press_timer);
    }
}

void route_key_state(uint32_t key, bool pressed) {
    const bool new_hold = pressed && (!last_key_pressed || pressed_key != key);
    if (new_hold) {
        pressed_key = key;
        press_started_at = lv_tick_get();
        long_press_sent = false;
        pressed_key_consumed = emit_global_key(key, false);
        ensure_long_press_timer();
        if (!pressed_key_consumed) {
            dispatch_nav_key(key);
        }
    }
    else if (!pressed && last_key_pressed && pressed_key == key) {
        if (key_release_listener) {
            key_release_listener(key, describe_key(key), key_release_listener_user_data);
        }
        pressed_key = 0;
        pressed_key_consumed = false;
        if (long_press_timer) {
            lv_timer_pause(long_press_timer);
        }
    }

    last_key = key;
    last_key_pressed = pressed;
}

void key_event_cb(lv_event_t* event) {
    LV_UNUSED(event);

    auto* indev = lv_indev_active();
    if (!indev) {
        return;
    }

#if !USE_DESKTOP
    auto* keypad = static_cast<EvdevKeypad*>(lv_indev_get_driver_data(indev));
    if (keypad) {
        // LVGL emits LV_EVENT_KEY on every poll, even when evdev had no new event.
        if (!keypad->router_event_pending) {
            return;
        }

        keypad->router_event_pending = false;
        const auto key = keypad->router_key;
        const bool pressed = keypad->router_pressed;

        route_key_state(key, pressed);
        return;
    }
#endif

    const auto key = lv_indev_get_key(indev);
    const bool pressed = lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED;

    route_key_state(key, pressed);
}

#if !USE_DESKTOP
uint32_t map_evdev_key(uint16_t code, bool shifted, bool caps_lock) {
    const bool upper = shifted ^ caps_lock;
    switch (code) {
        case KEY_ESC:
            return LV_KEY_ESC;
        case KEY_LEFT:
            return LV_KEY_LEFT;
        case KEY_UP:
            return LV_KEY_UP;
        case KEY_DOWN:
            return LV_KEY_DOWN;
        case KEY_RIGHT:
            return LV_KEY_RIGHT;
        case KEY_ENTER:
        case KEY_KPENTER:
            return LV_KEY_ENTER;
        case KEY_TAB:
            return '\t';
        case KEY_BACKSPACE:
            return LV_KEY_BACKSPACE;
        case KEY_SPACE:
            return ' ';
#define MAP_LETTER(letter) case KEY_##letter: return upper ? #letter[0] : (#letter[0] + ('a' - 'A'))
        MAP_LETTER(A); MAP_LETTER(B); MAP_LETTER(C); MAP_LETTER(D); MAP_LETTER(E); MAP_LETTER(F);
        MAP_LETTER(G); MAP_LETTER(H); MAP_LETTER(I); MAP_LETTER(J); MAP_LETTER(K); MAP_LETTER(L);
        MAP_LETTER(M); MAP_LETTER(N); MAP_LETTER(O); MAP_LETTER(P); MAP_LETTER(Q); MAP_LETTER(R);
        MAP_LETTER(S); MAP_LETTER(T); MAP_LETTER(U); MAP_LETTER(V); MAP_LETTER(W); MAP_LETTER(X);
        MAP_LETTER(Y); MAP_LETTER(Z);
#undef MAP_LETTER
        case KEY_0: return shifted ? ')' : '0';
        case KEY_1: return shifted ? '!' : '1';
        case KEY_2: return shifted ? '@' : '2';
        case KEY_3: return shifted ? '#' : '3';
        case KEY_4: return shifted ? '$' : '4';
        case KEY_5: return shifted ? '%' : '5';
        case KEY_6: return shifted ? '^' : '6';
        case KEY_7: return shifted ? '&' : '7';
        case KEY_8: return shifted ? '*' : '8';
        case KEY_9: return shifted ? '(' : '9';
        case KEY_COMMA: return shifted ? '<' : ',';
        case KEY_DOT: return shifted ? '>' : '.';
        case KEY_MINUS: return shifted ? '_' : '-';
        case KEY_EQUAL: return shifted ? '+' : '=';
        case KEY_SEMICOLON: return shifted ? ':' : ';';
        case KEY_APOSTROPHE: return shifted ? '"' : '\'';
        case KEY_BACKSLASH: return shifted ? '|' : '\\';
        case KEY_LEFTBRACE: return shifted ? '{' : '[';
        case KEY_RIGHTBRACE: return shifted ? '}' : ']';
        case KEY_SLASH: return shifted ? '?' : '/';
        case KEY_GRAVE: return shifted ? '~' : '`';
        case KEY_DELETE: return kKeyDelete;
        case KEY_HOME: return kKeyHome;
        case KEY_END: return kKeyEnd;
        case KEY_PAGEUP: return kKeyPageUp;
        case KEY_PAGEDOWN: return kKeyPageDown;
        case KEY_LEFTSHIFT:
        case KEY_RIGHTSHIFT:
            return kKeyShift;
        case KEY_LEFTCTRL:
        case KEY_RIGHTCTRL:
            return kKeyCtrl;
        case KEY_LEFTALT:
        case KEY_RIGHTALT:
            return kKeyAlt;
        case KEY_LEFTMETA:
        case KEY_RIGHTMETA:
            return kKeyMeta;
        case KEY_CAPSLOCK:
            return kKeyCapsLock;
        case KEY_FN:
            return kKeyFn;
        case KEY_SYSRQ:
            return kKeyPrintScreen;
        case KEY_HELP:
            return kKeyHelp;
        default:
            return 0;
    }
}

bool has_nav_keys(int fd) {
    unsigned long key_bits[(KEY_MAX / (sizeof(unsigned long) * 8)) + 1] = {};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) {
        return false;
    }

    auto has_key = [&](int code) {
        const auto bits_per_word = static_cast<int>(sizeof(unsigned long) * 8);
        return (key_bits[code / bits_per_word] & (1UL << (code % bits_per_word))) != 0;
    };

    return has_key(KEY_ESC) || has_key(KEY_LEFT) || has_key(KEY_RIGHT) || has_key(KEY_UP) ||
           has_key(KEY_DOWN) || has_key(KEY_ENTER) || has_key(KEY_TAB) || has_key(KEY_A) ||
           has_key(KEY_Z) || has_key(KEY_SPACE) || has_key(KEY_SYSRQ) || has_key(KEY_HELP);
}

void evdev_read_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    auto* keypad = static_cast<EvdevKeypad*>(lv_indev_get_driver_data(indev));
    data->continue_reading = false;
    if (!keypad) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    input_event input{};
    while (read(keypad->fd, &input, sizeof(input)) == sizeof(input)) {
        if (input.type != EV_KEY) {
            continue;
        }

        if (input.code == KEY_LEFTSHIFT) {
            keypad->shift_left = (input.value != 0);
        } else if (input.code == KEY_RIGHTSHIFT) {
            keypad->shift_right = (input.value != 0);
        } else if (input.code == KEY_LEFTCTRL) {
            keypad->ctrl_left = (input.value != 0);
        } else if (input.code == KEY_RIGHTCTRL) {
            keypad->ctrl_right = (input.value != 0);
        } else if (input.code == KEY_LEFTALT) {
            keypad->alt_left = (input.value != 0);
        } else if (input.code == KEY_RIGHTALT) {
            keypad->alt_right = (input.value != 0);
        } else if (input.code == KEY_LEFTMETA) {
            keypad->meta_left = (input.value != 0);
        } else if (input.code == KEY_RIGHTMETA) {
            keypad->meta_right = (input.value != 0);
        } else if (input.code == KEY_FN) {
            keypad->fn = (input.value != 0);
        } else if (input.code == KEY_CAPSLOCK && input.value == 1) {
            keypad->caps_lock = !keypad->caps_lock;
        }

        const bool shifted = keypad->shift_left || keypad->shift_right;
        active_modifiers.shift = shifted;
        active_modifiers.ctrl = keypad->ctrl_left || keypad->ctrl_right;
        active_modifiers.alt = keypad->alt_left || keypad->alt_right;
        active_modifiers.meta = keypad->meta_left || keypad->meta_right;
        active_modifiers.caps_lock = keypad->caps_lock;
        active_modifiers.fn = keypad->fn;

        const auto key = map_evdev_key(input.code, shifted, keypad->caps_lock);
        if (!key || input.value == 2) {
            continue;
        }

        keypad->key = key;
        keypad->state = input.value ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        keypad->router_event_pending = true;
        keypad->router_key = key;
        keypad->router_pressed = keypad->state == LV_INDEV_STATE_PRESSED;
        data->continue_reading = true;
        break;
    }

    data->key = keypad->key;
    data->state = keypad->state;
}

void evdev_delete_cb(lv_event_t* event) {
    auto* indev = static_cast<lv_indev_t*>(lv_event_get_target(event));
    auto* keypad = static_cast<EvdevKeypad*>(lv_indev_get_driver_data(indev));
    if (!keypad) {
        return;
    }

    if (keypad == primary_keypad) {
        primary_keypad = nullptr;
    }
    if (keypad->fd >= 0) {
        close(keypad->fd);
    }
    delete keypad;
}

lv_indev_t* create_keypad_from_fd(int fd, const char* path) {
    auto* keypad = new EvdevKeypad;
    keypad->fd = fd;
    if (path) {
        keypad->path = path;
    }

    auto* indev = lv_indev_create();
    if (!indev) {
        delete keypad;
        close(fd);
        return nullptr;
    }

    lv_indev_set_type(indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(indev, evdev_read_cb);
    lv_indev_set_driver_data(indev, keypad);
    lv_indev_add_event_cb(indev, evdev_delete_cb, LV_EVENT_DELETE, nullptr);
    attach_key_router(indev);
    if (!primary_keypad) {
        primary_keypad = keypad;
    }
    return indev;
}

lv_indev_t* try_create_keypad(const char* path) {
    if (!path || path[0] == '\0') {
        return nullptr;
    }

    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        LV_LOG_WARN("failed to open input device %s: %s", path, strerror(errno));
        return nullptr;
    }

    if (!has_nav_keys(fd)) {
        close(fd);
        return nullptr;
    }

    LV_LOG_INFO("using evdev key input %s", path);
    return create_keypad_from_fd(fd, path);
}

void discover_keypads(lv_display_t* display) {
    const char* configured_device = APP_KEY_INPUT_DEVICE;
    if (configured_device[0] != '\0') {
        auto* indev = try_create_keypad(configured_device);
        if (indev) {
            lv_indev_set_display(indev, display);
        }
        return;
    }

    auto* dir = opendir("/dev/input");
    if (!dir) {
        LV_LOG_WARN("failed to open /dev/input: %s", strerror(errno));
        return;
    }

    while (auto* entry = readdir(dir)) {
        if (std::strncmp(entry->d_name, "event", 5) != 0) {
            continue;
        }

        std::string path = "/dev/input/";
        path += entry->d_name;
        auto* indev = try_create_keypad(path.c_str());
        if (indev) {
            lv_indev_set_display(indev, display);
        }
    }

    closedir(dir);
}
#endif

} // namespace

void init_key_input(lv_display_t* display) {
#if !USE_DESKTOP
    discover_keypads(display);
#else
    LV_UNUSED(display);
#endif
}

void reopen_key_input() {
#if !USE_DESKTOP
    if (!primary_keypad || primary_keypad->path.empty()) {
        return;
    }
    const int new_fd = open(primary_keypad->path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (new_fd < 0) {
        LV_LOG_WARN("failed to reopen input device %s: %s", primary_keypad->path.c_str(), strerror(errno));
        return;
    }
    if (primary_keypad->fd >= 0) {
        close(primary_keypad->fd);
    }
    primary_keypad->fd = new_fd;
    primary_keypad->state = LV_INDEV_STATE_RELEASED;
    primary_keypad->router_event_pending = false;
    primary_keypad->shift_left = false;
    primary_keypad->shift_right = false;
    primary_keypad->ctrl_left = false;
    primary_keypad->ctrl_right = false;
    primary_keypad->alt_left = false;
    primary_keypad->alt_right = false;
    primary_keypad->meta_left = false;
    primary_keypad->meta_right = false;
    primary_keypad->fn = false;
    active_modifiers = {};
    LV_LOG_INFO("reopened evdev key input %s", primary_keypad->path.c_str());
#endif
}

void attach_key_router(lv_indev_t* indev) {
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_KEYPAD) {
        return;
    }

    lv_indev_add_event_cb(indev, key_event_cb, LV_EVENT_KEY, nullptr);
}

void set_nav_shortcut_mode(bool enabled) {
    nav_shortcut_mode = enabled;
}

void register_nav_button(size_t index, lv_obj_t* button) {
    if (index >= nav_buttons.size()) {
        return;
    }

    nav_buttons[index] = button;
}

void unregister_nav_button(size_t index, lv_obj_t* button) {
    if (index >= nav_buttons.size()) {
        return;
    }

    if (!button || nav_buttons[index] == button) {
        nav_buttons[index] = nullptr;
    }
}

void set_key_release_listener(KeyReleaseListener listener, void* user_data) {
    key_release_listener = listener;
    key_release_listener_user_data = user_data;
}

void clear_key_release_listener(KeyReleaseListener listener, void* user_data) {
    if (key_release_listener == listener && key_release_listener_user_data == user_data) {
        key_release_listener = nullptr;
        key_release_listener_user_data = nullptr;
    }
}

void set_global_key_listener(GlobalKeyListener listener, void* user_data) {
    global_key_listener = listener;
    global_key_listener_user_data = user_data;
}

void clear_global_key_listener(GlobalKeyListener listener, void* user_data) {
    if (global_key_listener == listener && global_key_listener_user_data == user_data) {
        global_key_listener = nullptr;
        global_key_listener_user_data = nullptr;
    }
}

ModifierState current_modifiers() {
    return active_modifiers;
}

const char* describe_key(uint32_t key) {
    switch (key) {
        case LV_KEY_ESC:
            return "Esc";
        case LV_KEY_LEFT:
            return "Left";
        case LV_KEY_RIGHT:
            return "Right";
        case LV_KEY_UP:
            return "Up";
        case LV_KEY_DOWN:
            return "Down";
        case LV_KEY_ENTER:
            return "Enter";
        case LV_KEY_BACKSPACE:
            return "Backspace";
        case '\t':
            return "Tab";
        case ' ':
            return "Space";
        case kKeyPrintScreen:
            return "PrintScreen";
        case kKeyHelp:
            return "Help";
        case kKeyDelete:
            return "Delete";
        case kKeyHome:
            return "Home";
        case kKeyEnd:
            return "End";
        case kKeyPageUp:
            return "PgUp";
        case kKeyPageDown:
            return "PgDn";
        case kKeyShift:
            return "Shift";
        case kKeyCtrl:
            return "Ctrl";
        case kKeyAlt:
            return "Alt";
        case kKeyMeta:
            return "Meta";
        case kKeyCapsLock:
            return "CapsLock";
        case kKeyFn:
            return "Fn";
        default:
            break;
    }

    static char buffer[24];
    if (key >= 32 && key <= 126) {
        std::snprintf(buffer, sizeof(buffer), "%c", static_cast<char>(key));
    }
    else {
        std::snprintf(buffer, sizeof(buffer), "Key_%u", key);
    }
    return buffer;
}

} // namespace platform
