#include "bridge_control.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#if !USE_DESKTOP
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace platform {
namespace {

#if USE_DESKTOP
bool desktop_bridge_running = false;
#else
constexpr const char* kBridgeService = "palm-ir-bridge.service";
constexpr const char* kInputAliasPath = "/dev/input/by-path/platform-3f804000.i2c-event";

int run_cmd(const char* cmd) {
    const int rc = std::system(cmd);
    if (rc == -1) return -1;
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

std::string read_alias_target() {
    std::error_code ec;
    auto target = std::filesystem::read_symlink(kInputAliasPath, ec);
    return ec ? std::string{} : target.string();
}

bool is_service_active() {
    return run_cmd("systemctl is-active --quiet palm-ir-bridge.service") == 0;
}

bool is_process_running() {
    return run_cmd("pgrep -f '[p]alm_ir_poc\\.py' >/dev/null 2>&1") == 0;
}
#endif

} // namespace

bool is_bridge_running() {
#if USE_DESKTOP
    return desktop_bridge_running;
#else
    return is_service_active() || is_process_running();
#endif
}

bool start_bridge(std::string* message) {
#if USE_DESKTOP
    desktop_bridge_running = true;
    if (message) *message = "Bridge started (sim)";
    return true;
#else
    if (is_bridge_running()) {
        if (message) *message = "Bridge already ON";
        return true;
    }

    const std::string before_target = read_alias_target();
    const int rc = run_cmd("sudo -n systemctl start palm-ir-bridge.service >/dev/null 2>&1");
    if (rc != 0) {
        if (message) *message = "Start failed (check sudoers/service)";
        return false;
    }

    // Wait briefly for the bridge to redirect the by-path input symlink.
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const std::string now_target = read_alias_target();
        if (!now_target.empty() && now_target != before_target && is_bridge_running()) {
            break;
        }
    }

    if (is_bridge_running()) {
        if (message) *message = "Bridge ON (IR listening)";
        return true;
    }
    if (message) *message = "Bridge exited on start";
    return false;
#endif
}

bool stop_bridge(std::string* message) {
#if USE_DESKTOP
    desktop_bridge_running = false;
    if (message) *message = "Bridge OFF (sim)";
    return true;
#else
    if (!is_bridge_running()) {
        if (message) *message = "Bridge already OFF";
        return true;
    }

    const std::string before_target = read_alias_target();
    const int rc = run_cmd("sudo -n systemctl stop palm-ir-bridge.service >/dev/null 2>&1");
    if (rc != 0) {
        if (message) *message = "Stop failed (check sudoers/service)";
        return false;
    }

    // Wait briefly for the bridge to restore the physical keyboard symlink.
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!is_bridge_running()) {
            const std::string now_target = read_alias_target();
            if (now_target.empty() || now_target != before_target) {
                break;
            }
        }
    }

    if (!is_bridge_running()) {
        if (message) *message = "Bridge OFF (IR disabled)";
        return true;
    }
    if (message) *message = "Manual bridge still running";
    return false;
#endif
}

} // namespace platform
