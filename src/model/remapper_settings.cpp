#include "remapper_settings.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace model {
namespace {

std::string trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

void set_if_present(const std::map<std::string, std::string>& values,
                    const std::string& key,
                    std::string& destination) {
    const auto it = values.find(key);
    if (it != values.end() && !it->second.empty()) {
        destination = it->second;
    }
}

} // namespace

RemapperSettings RemapperSettings::defaults() {
    RemapperSettings settings;
    settings.key_order = {
        "Tab", "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "Ü", "ß", "Backspace",
        "CapsLock", "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ö", "Ä", "Enter",
        "LeftShift", "Y", "X", "C", "V", "B", "N", "M", "Comma", "Period", "Up", "RightShift", "Hash",
        "LeftCtrl", "LeftMeta", "LeftAlt", "Fn", "Space", "RightSpace", "RightFn", "Left", "Down", "Right", "Delete"
    };

    const std::vector<std::pair<std::string, std::string>> base = {
        {"Tab", "KEY_TAB"}, {"Q", "KEY_Q"}, {"W", "KEY_W"}, {"E", "KEY_E"}, {"R", "KEY_R"},
        {"T", "KEY_T"}, {"Z", "KEY_Z"}, {"U", "KEY_U"}, {"I", "KEY_I"}, {"O", "KEY_O"},
        {"P", "KEY_P"}, {"Ü", "KEY_LEFTBRACE"}, {"ß", "KEY_MINUS"}, {"Backspace", "KEY_BACKSPACE"},
        {"CapsLock", "KEY_CAPSLOCK"}, {"A", "KEY_A"}, {"S", "KEY_S"}, {"D", "KEY_D"}, {"F", "KEY_F"},
        {"G", "KEY_G"}, {"H", "KEY_H"}, {"J", "KEY_J"}, {"K", "KEY_K"}, {"L", "KEY_L"},
        {"Ö", "KEY_SEMICOLON"}, {"Ä", "KEY_APOSTROPHE"}, {"Enter", "KEY_ENTER"},
        {"LeftShift", "KEY_LEFTSHIFT"}, {"Y", "KEY_Y"}, {"X", "KEY_X"}, {"C", "KEY_C"},
        {"V", "KEY_V"}, {"B", "KEY_B"}, {"N", "KEY_N"}, {"M", "KEY_M"},
        {"Comma", "KEY_COMMA"}, {"Period", "KEY_DOT"}, {"RightShift", "KEY_RIGHTSHIFT"}, {"Hash", "KEY_BACKSLASH"},
        {"LeftCtrl", "KEY_LEFTCTRL"}, {"LeftMeta", "KEY_LEFTMETA"}, {"LeftAlt", "KEY_LEFTALT"},
        {"Fn", "KEY_FN"}, {"Space", "KEY_SPACE"}, {"RightSpace", "KEY_SPACE"}, {"RightFn", "KEY_FN"}, {"Left", "KEY_LEFT"}, {"Down", "KEY_DOWN"},
        {"Right", "KEY_RIGHT"}, {"Up", "KEY_UP"}, {"Delete", "KEY_DELETE"}
    };
    for (const auto& entry : base) {
        settings.base[entry.first] = entry.second;
    }

    const std::vector<std::pair<std::string, std::string>> fn = {
        {"Q", "KEY_1"}, {"W", "KEY_2"}, {"E", "KEY_3"}, {"R", "KEY_4"}, {"T", "KEY_5"},
        {"Z", "KEY_6"}, {"U", "KEY_7"}, {"I", "KEY_8"}, {"O", "KEY_9"}, {"P", "KEY_0"},
        {"Ü", "KEY_RIGHTBRACE"}, {"C", "KEY_ESC"}, {"Left", "KEY_HOME"}, {"Down", "KEY_PAGEDOWN"},
        {"Right", "KEY_END"}, {"Up", "KEY_PAGEUP"}
    };
    for (const auto& entry : fn) {
        settings.fn[entry.first] = entry.second;
    }
    return settings;
}

std::string RemapperSettings::user_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME")) {
        if (*xdg) {
            return (std::filesystem::path(xdg) / "palm-ir-remapper" / "keymap.ini").string();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        if (*home) {
            return (std::filesystem::path(home) / ".config" / "palm-ir-remapper" / "keymap.ini").string();
        }
    }
    return "/tmp/palm-ir-remapper-keymap.ini";
}

std::string RemapperSettings::system_path() {
    return "/usr/share/APPLaunch/share/palm-ir-remapper/keymap.ini";
}

bool RemapperSettings::load(std::string* error) {
    *this = defaults();
    const std::vector<std::string> paths = {system_path(), user_path()};
    for (const auto& path : paths) {
        std::ifstream input(path);
        if (!input) {
            continue;
        }

        std::string section;
        std::string line;
        while (std::getline(input, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#' || line[0] == ';') {
                continue;
            }
            if (line.front() == '[' && line.back() == ']') {
                section = line.substr(1, line.size() - 2);
                continue;
            }
            const auto equals = line.find('=');
            if (equals == std::string::npos) {
                continue;
            }
            const auto key = trim(line.substr(0, equals));
            const auto value = trim(line.substr(equals + 1));
            if (section == "base") {
                base[key] = value;
            } else if (section == "fn") {
                fn[key] = value;
            } else if (section == "actions") {
                actions[key] = value;
            } else if (section == "options") {
                if (key == "shift_mode") shift_mode = value;
                if (key == "fn_mode") fn_mode = value;
                if (key == "match_limit_us") match_limit_us = std::stoi(value);
                if (key == "repeat_guard_ms") repeat_guard_ms = std::stoi(value);
            }
        }
    }

    if (error) {
        error->clear();
    }
    return true;
}

bool RemapperSettings::save(std::string* error) const {
    const auto path = std::filesystem::path(user_path());
    std::error_code fs_error;
    std::filesystem::create_directories(path.parent_path(), fs_error);
    if (fs_error) {
        if (error) *error = fs_error.message();
        return false;
    }

    std::ofstream output(path, std::ios::trunc);
    if (!output) {
        if (error) *error = "could not open " + path.string();
        return false;
    }
    output << "[options]\n"
           << "match_limit_us=" << match_limit_us << "\n"
           << "repeat_guard_ms=" << repeat_guard_ms << "\n"
           << "shift_mode=" << shift_mode << "\n"
           << "fn_mode=" << fn_mode << "\n\n"
           << "[base]\n";
    for (const auto& key : key_order) {
        const auto it = base.find(key);
        if (it != base.end()) output << key << '=' << it->second << '\n';
    }
    output << "\n[fn]\n";
    for (const auto& key : key_order) {
        const auto it = fn.find(key);
        if (it != fn.end()) output << key << '=' << it->second << '\n';
    }
    output << "\n[actions]\n";
    for (const auto& entry : actions) {
        output << entry.first << '=' << entry.second << '\n';
    }
    if (!output) {
        if (error) *error = "failed while writing " + path.string();
        return false;
    }
    if (error) error->clear();
    return true;
}

} // namespace model
