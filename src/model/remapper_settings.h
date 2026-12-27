#pragma once

#include <map>
#include <string>
#include <vector>

namespace model {

struct RemapperSettings {
    std::vector<std::string> key_order;
    std::map<std::string, std::string> base;
    std::map<std::string, std::string> fn;
    std::map<std::string, std::string> actions;
    std::string shift_mode = "oneshot";
    std::string fn_mode = "oneshot";
    int match_limit_us = 30;
    int repeat_guard_ms = 150;

    static RemapperSettings defaults();
    static std::string user_path();
    static std::string system_path();

    bool load(std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;
};

} // namespace model
