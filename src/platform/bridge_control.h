#pragma once

#include <string>

namespace platform {

bool is_bridge_running();
bool start_bridge(std::string* message = nullptr);
bool stop_bridge(std::string* message = nullptr);

} // namespace platform
