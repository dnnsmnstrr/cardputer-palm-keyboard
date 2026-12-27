#include "apple_screen.h"

#include "remapper_settings.h"
#include "asset_manager.h"
#include "bindings.h"
#include "bridge_control.h"
#include "linux_input.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace screen {
namespace {

constexpr size_t kCalibTargetTaps = 5;
constexpr uint32_t kCalibAdvancePauseMs = 900;
constexpr const char* kCalibCmdPath = "/tmp/palm-ir-calib-cmd.json";
constexpr const char* kCalibEventsPath = "/tmp/palm-ir-calib-events.jsonl";
constexpr const char* kBridgeStatePath = "/tmp/palm-ir-state.json";
constexpr const char* kSystemTemplatesPath = "/usr/share/APPLaunch/share/palm-ir-remapper/palm_ir_templates.json";

std::string user_templates_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME")) {
        if (*xdg) {
            return (std::filesystem::path(xdg) / "palm-ir-remapper" / "palm_ir_templates.json").string();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        if (*home) {
            return (std::filesystem::path(home) / ".config" / "palm-ir-remapper" / "palm_ir_templates.json").string();
        }
    }
    return "/tmp/palm_ir_templates.json";
}

bool parse_int_array(const std::string& text, size_t start_pos, std::vector<int>& out, size_t& end_pos) {
    out.clear();
    const auto open = text.find('[', start_pos);
    if (open == std::string::npos) return false;
    const auto close = text.find(']', open + 1);
    if (close == std::string::npos) return false;
    size_t pos = open + 1;
    while (pos < close) {
        while (pos < close && !std::isdigit(static_cast<unsigned char>(text[pos])) && text[pos] != '-') {
            ++pos;
        }
        if (pos >= close) break;
        char* num_end = nullptr;
        long value = std::strtol(text.c_str() + pos, &num_end, 10);
        if (!num_end || num_end == text.c_str() + pos) break;
        out.push_back(static_cast<int>(value));
        pos = static_cast<size_t>(num_end - text.c_str());
    }
    end_pos = close + 1;
    return !out.empty();
}

std::map<std::string, std::vector<std::vector<int>>> load_templates_json(const std::string& path) {
    std::map<std::string, std::vector<std::vector<int>>> result;
    std::ifstream in(path);
    if (!in) return result;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string data = ss.str();

    size_t pos = 0;
    while (pos < data.size()) {
        const auto q1 = data.find('"', pos);
        if (q1 == std::string::npos) break;
        const auto q2 = data.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        const std::string key = data.substr(q1 + 1, q2 - q1 - 1);
        const auto colon = data.find(':', q2 + 1);
        if (colon == std::string::npos) break;
        const auto outer_open = data.find('[', colon + 1);
        if (outer_open == std::string::npos) break;

        std::vector<std::vector<int>> samples;
        size_t cur = outer_open + 1;
        while (cur < data.size()) {
            while (cur < data.size() && std::isspace(static_cast<unsigned char>(data[cur]))) ++cur;
            if (cur < data.size() && data[cur] == ']') {
                cur++;
                break;
            }
            if (cur < data.size() && data[cur] == ',') {
                cur++;
                continue;
            }
            std::vector<int> sample;
            size_t next_cur = cur;
            if (parse_int_array(data, cur, sample, next_cur)) {
                samples.push_back(std::move(sample));
                cur = next_cur;
            } else {
                break;
            }
        }
        if (!samples.empty()) {
            result[key] = std::move(samples);
        }
        pos = cur;
    }
    return result;
}

std::vector<int> median_template(const std::vector<std::vector<int>>& taps) {
    if (taps.empty()) return {};
    std::map<size_t, std::vector<std::vector<int>>> by_len;
    for (const auto& t : taps) {
        by_len[t.size()].push_back(t);
    }
    const std::vector<std::vector<int>>* best = nullptr;
    for (const auto& entry : by_len) {
        if (!best || entry.second.size() > best->size()) {
            best = &entry.second;
        }
    }
    if (!best || best->empty()) return {};
    const size_t len = best->front().size();
    std::vector<int> med(len, 0);
    for (size_t i = 0; i < len; ++i) {
        std::vector<int> vals;
        vals.reserve(best->size());
        for (const auto& sample : *best) {
            vals.push_back(sample[i]);
        }
        std::sort(vals.begin(), vals.end());
        med[i] = vals[vals.size() / 2];
    }
    return med;
}

double burst_distance(const std::vector<int>& a, const std::vector<int>& b) {
    if (a.size() != b.size() || a.empty()) return 1e9;
    const double p0_err = static_cast<double>(std::abs(a[0] - b[0]));
    if (a.size() == 1) return p0_err;
    double raw_sum = 0.0;
    double cum_sum = 0.0;
    long ca = 0, cb = 0;
    for (size_t i = 1; i < a.size(); ++i) {
        raw_sum += std::abs(a[i] - b[i]);
        ca += a[i];
        cb += b[i];
        cum_sum += std::abs(ca - cb);
    }
    const double post_n = static_cast<double>(a.size() - 1);
    return 0.65 * (cum_sum / post_n) + 0.25 * (raw_sum / post_n) + 0.10 * p0_err;
}

std::vector<std::vector<int>> cluster_templates(const std::vector<std::vector<int>>& taps) {
    std::vector<std::vector<std::vector<int>>> clusters;
    for (const auto& tap : taps) {
        bool placed = false;
        for (auto& cluster : clusters) {
            const auto& ref = cluster.front();
            if (ref.size() == tap.size() && burst_distance(ref, tap) <= 35.0) {
                cluster.push_back(tap);
                placed = true;
                break;
            }
        }
        if (!placed) {
            clusters.push_back({tap});
        }
    }
    std::vector<std::vector<int>> out;
    for (const auto& cluster : clusters) {
        auto med = median_template(cluster);
        if (!med.empty()) out.push_back(std::move(med));
    }
    return out;
}

bool is_near_duplicate(const std::vector<int>& a, const std::vector<int>& b) {
    return burst_distance(a, b) <= 15.0;
}

std::string key_to_linux_name(uint32_t key) {
    if (key >= 'a' && key <= 'z') {
        return std::string("KEY_") + static_cast<char>(key - ('a' - 'A'));
    }
    if (key >= 'A' && key <= 'Z') {
        return std::string("KEY_") + static_cast<char>(key);
    }
    if (key >= '0' && key <= '9') {
        return std::string("KEY_") + static_cast<char>(key);
    }
    switch (key) {
        case '\t': return "KEY_TAB";
        case ' ': return "KEY_SPACE";
        case LV_KEY_ENTER: return "KEY_ENTER";
        case LV_KEY_BACKSPACE: return "KEY_BACKSPACE";
        case LV_KEY_LEFT: return "KEY_LEFT";
        case LV_KEY_DOWN: return "KEY_DOWN";
        case LV_KEY_RIGHT: return "KEY_RIGHT";
        case LV_KEY_UP: return "KEY_UP";
        case '[': case '{': return "KEY_LEFTBRACE";
        case ']': case '}': return "KEY_RIGHTBRACE";
        case '-': case '_': return "KEY_MINUS";
        case '=': case '+': return "KEY_EQUAL";
        case ';': case ':': return "KEY_SEMICOLON";
        case '\'': case '"': return "KEY_APOSTROPHE";
        case '\\': case '|': return "KEY_BACKSLASH";
        case ',': case '<': return "KEY_COMMA";
        case '.': case '>': return "KEY_DOT";
        case platform::kKeyDelete: return "KEY_DELETE";
        case platform::kKeyHome: return "KEY_HOME";
        case platform::kKeyEnd: return "KEY_END";
        case platform::kKeyPageUp: return "KEY_PAGEUP";
        case platform::kKeyPageDown: return "KEY_PAGEDOWN";
        case platform::kKeyShift: return "KEY_LEFTSHIFT";
        case platform::kKeyCtrl: return "KEY_LEFTCTRL";
        case platform::kKeyAlt: return "KEY_LEFTALT";
        case platform::kKeyMeta: return "KEY_LEFTMETA";
        case platform::kKeyCapsLock: return "KEY_CAPSLOCK";
        case platform::kKeyFn: return "KEY_FN";
        default: return "";
    }
}

std::string format_burst_summary(const std::vector<int>& widths) {
    if (widths.empty()) return "";
    const size_t pulses = (widths.size() + 1) / 2;
    std::ostringstream ss;
    ss << pulses << "p [";
    for (size_t i = 0; i < widths.size(); ++i) {
        if (i > 0) ss << ',';
        ss << widths[i];
    }
    ss << ']';
    return ss.str();
}

} // namespace

AppleScreen::AppleScreen(viewmodel::BaseViewModel& view_model, app::AssetManager& assets)
    : BaseScreen(view_model, assets) {
    settings_.load();
    bridge_running_ = platform::is_bridge_running();
    init();
}

AppleScreen::~AppleScreen() {
    if (calib_timer_) {
        lv_timer_delete(calib_timer_);
        calib_timer_ = nullptr;
    }
    if (calib_mode_) {
        write_calib_cmd("live");
        calib_mode_ = false;
    }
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
    const lv_font_t* help_font = assets().load_standard_font(11, app::StandardFontWeight::Regular);
    lv_obj_set_style_text_font(title_, title_font ? title_font : &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_font(detail_, body_font ? body_font : &lv_font_montserrat_14, 0);
    const lv_font_t* ta_font = body_font ? body_font : &lv_font_montserrat_14;
    lv_obj_set_style_text_font(test_area_, ta_font, 0);
    lv_obj_set_style_text_font(test_area_, ta_font, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(test_area_, ta_font, LV_PART_CURSOR);
    if (lv_obj_t* ta_label = lv_textarea_get_label(test_area_)) {
        lv_obj_set_style_text_font(ta_label, ta_font, 0);
    }
    lv_obj_set_style_text_font(help_, help_font ? help_font : &lv_font_montserrat_12, 0);
    lv_obj_set_width(title_, LV_PCT(100));
    lv_obj_set_width(detail_, LV_PCT(100));
    lv_obj_set_size(test_area_, LV_PCT(100), 58);
    lv_obj_set_width(help_, LV_PCT(100));
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(detail_, LV_LABEL_LONG_DOT);
    lv_textarea_set_max_length(test_area_, 256);
    lv_obj_set_style_pad_top(test_area_, 8, 0);
    lv_obj_set_style_pad_bottom(test_area_, 6, 0);
    lv_obj_set_style_pad_hor(test_area_, 6, 0);
    lv_textarea_set_cursor_pos(test_area_, 0);
    lv_obj_add_state(test_area_, LV_STATE_FOCUSED);
    lv_obj_add_flag(test_area_, LV_OBJ_FLAG_HIDDEN);
    reactive::bind_theme(title_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(detail_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    reactive::bind_theme(help_, view_model().dark_mode_subject(), reactive::ThemeRole::Text);
    refresh();
}

void AppleScreen::write_calib_cmd(const std::string& mode) {
    const std::string key = (!settings_.key_order.empty() && index_ < settings_.key_order.size())
                                ? settings_.key_order[index_]
                                : "";
    std::ofstream out(kCalibCmdPath, std::ios::trunc);
    if (!out) return;
    out << "{\"mode\":\"" << mode << "\",\"key\":\"" << key << "\",\"seq\":" << calib_seq_ << "}\n";
}

void AppleScreen::begin_calib_key() {
    ++calib_seq_;
    calib_pause_until_ = 0;
    calib_lines_read_ = 0;
    calib_current_taps_.clear();
    calib_last_burst_.clear();
    calib_saved_key_.clear();
    write_calib_cmd("capture");
}

void AppleScreen::start_calibration(bool append_mode) {
    calib_mode_ = true;
    calib_append_mode_ = append_mode;
    test_mode_ = false;
    calib_results_.clear();
    status_.clear();
    begin_calib_key();
    if (!calib_timer_) {
        calib_timer_ = lv_timer_create(calib_timer_cb, 100, this);
    } else {
        lv_timer_resume(calib_timer_);
    }
    refresh();
}

void AppleScreen::stop_calibration(bool save_results) {
    if (calib_timer_) {
        lv_timer_pause(calib_timer_);
    }
    calib_mode_ = false;
    if (save_results && !calib_results_.empty()) {
        std::string note;
        if (save_calibrated_templates(&note)) {
            status_ = "Saved " + std::to_string(calib_results_.size()) + " key(s)";
            if (!note.empty()) {
                status_ += " (" + note + ")";
            }
            ++calib_seq_;
            write_calib_cmd("reload");
        } else {
            status_ = "Calib save failed: " + note;
            ++calib_seq_;
            write_calib_cmd("live");
        }
    } else {
        ++calib_seq_;
        write_calib_cmd("reload");
        status_ = "Calibration done";
    }
    refresh();
}

bool AppleScreen::save_calibrated_templates(std::string* error) {
    auto merged = load_templates_json(kSystemTemplatesPath);
    const std::string user_path = user_templates_path();
    auto existing_user = load_templates_json(user_path);
    for (auto& entry : existing_user) {
        merged[entry.first] = std::move(entry.second);
    }
    size_t skipped_collisions = 0;
    for (const auto& entry : calib_results_) {
        if (calib_append_mode_) {
            auto& existing = merged[entry.first];
            for (const auto& sample : entry.second) {
                bool dup = false;
                for (const auto& prev : existing) {
                    if (is_near_duplicate(prev, sample)) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                // Cross-key collision guard: don't append a sample that matches another key.
                bool collides = false;
                for (const auto& other : merged) {
                    if (other.first == entry.first) continue;
                    for (const auto& other_sample : other.second) {
                        if (burst_distance(other_sample, sample) <= 15.0) {
                            collides = true;
                            break;
                        }
                    }
                    if (collides) break;
                }
                if (collides) {
                    ++skipped_collisions;
                    continue;
                }
                existing.push_back(sample);
            }
        } else {
            merged[entry.first] = entry.second;
        }
    }
    if (skipped_collisions > 0 && error) {
        *error = "skipped " + std::to_string(skipped_collisions) + " colliding sample(s)";
    }

    const auto fs_path = std::filesystem::path(user_path);
    std::error_code ec;
    std::filesystem::create_directories(fs_path.parent_path(), ec);
    if (ec) {
        if (error) *error = ec.message();
        return false;
    }

    std::ofstream out(fs_path, std::ios::trunc);
    if (!out) {
        if (error) *error = "cannot write " + user_path;
        return false;
    }

    out << "{\n";
    bool first_key = true;
    auto write_key = [&](const std::string& key, const std::vector<std::vector<int>>& samples) {
        if (!first_key) out << ",\n";
        first_key = false;
        out << "  \"" << key << "\": [\n";
        for (size_t s = 0; s < samples.size(); ++s) {
            out << "    [";
            for (size_t i = 0; i < samples[s].size(); ++i) {
                if (i > 0) out << ", ";
                out << samples[s][i];
            }
            out << "]" << (s + 1 < samples.size() ? ",\n" : "\n");
        }
        out << "  ]";
    };

    std::map<std::string, bool> written;
    for (const auto& key : settings_.key_order) {
        const auto it = merged.find(key);
        if (it != merged.end()) {
            write_key(it->first, it->second);
            written[it->first] = true;
        }
    }
    for (const auto& entry : merged) {
        if (!written[entry.first]) {
            write_key(entry.first, entry.second);
        }
    }
    out << "\n}\n";
    if (!out) {
        if (error) *error = "write error";
        return false;
    }
    return true;
}

void AppleScreen::poll_calibration() {
    if (!calib_mode_) return;
    if (calib_pause_until_ != 0) {
        if (lv_tick_elaps(calib_pause_until_) < kCalibAdvancePauseMs) {
            return;
        }
        begin_calib_key();
        refresh();
        return;
    }
    std::ifstream in(kCalibEventsPath);
    if (!in) return;

    std::string line;
    size_t matching_index = 0;
    bool updated = false;
    const std::string seq_token = "\"seq\": " + std::to_string(calib_seq_) + ",";
    const std::string seq_token_compact = "\"seq\":" + std::to_string(calib_seq_) + ",";
    while (std::getline(in, line)) {
        if (line.find(seq_token) == std::string::npos &&
            line.find(seq_token_compact) == std::string::npos) {
            continue;
        }
        if (matching_index++ < calib_current_taps_.size()) {
            continue;
        }
        const auto wpos = line.find("\"widths\"");
        if (wpos == std::string::npos) continue;
        std::vector<int> widths;
        size_t end_pos = 0;
        if (parse_int_array(line, wpos, widths, end_pos)) {
            calib_current_taps_.push_back(widths);
            calib_last_burst_ = format_burst_summary(widths);
            updated = true;
            if (calib_current_taps_.size() >= kCalibTargetTaps) {
                std::string finished_label;
                if (index_ < settings_.key_order.size()) {
                    finished_label = settings_.key_order[index_];
                    if (calib_append_mode_) {
                        auto samples = cluster_templates(calib_current_taps_);
                        if (!samples.empty()) {
                            auto& dst = calib_results_[finished_label];
                            for (auto& s : samples) {
                                dst.push_back(std::move(s));
                            }
                        }
                    } else {
                        const auto med = median_template(calib_current_taps_);
                        if (!med.empty()) {
                            calib_results_[finished_label] = {med};
                        }
                    }
                    // Auto-save immediately so exiting with ESC never discards completed keys.
                    std::string note;
                    if (save_calibrated_templates(&note)) {
                        calib_results_.clear();
                    }
                }
                if (index_ + 1 < settings_.key_order.size()) {
                    ++index_;
                    calib_saved_key_ = finished_label;
                    calib_current_taps_.clear();
                    calib_pause_until_ = lv_tick_get();
                    if (calib_pause_until_ == 0) calib_pause_until_ = 1;
                    ++calib_seq_;
                    write_calib_cmd("pause");
                    refresh();
                    return;
                } else {
                    stop_calibration(true);
                    return;
                }
            }
        }
    }
    if (updated) {
        refresh();
    }
}

void AppleScreen::poll_bridge_state() {
    if (!test_mode_ && !find_mode_) return;
    std::ifstream in(kBridgeStatePath);
    if (!in) return;
    std::string line;
    if (!std::getline(in, line)) return;

    const bool shift_on = line.find("\"shift\": true") != std::string::npos ||
                          line.find("\"shift\":true") != std::string::npos;
    const bool fn_on = line.find("\"fn\": true") != std::string::npos ||
                       line.find("\"fn\":true") != std::string::npos;
    int seq = palm_state_seq_;
    const auto spos = line.find("\"seq\"");
    if (spos != std::string::npos) {
        const auto colon = line.find(':', spos);
        if (colon != std::string::npos) {
            seq = std::atoi(line.c_str() + colon + 1);
        }
    }
    std::string last_mod;
    const auto lpos = line.find("\"last\"");
    if (lpos != std::string::npos) {
        const auto colon = line.find(':', lpos);
        const auto q1 = colon != std::string::npos ? line.find('"', colon + 1) : std::string::npos;
        const auto q2 = q1 != std::string::npos ? line.find('"', q1 + 1) : std::string::npos;
        if (q1 != std::string::npos && q2 != std::string::npos) {
            last_mod = line.substr(q1 + 1, q2 - q1 - 1);
        }
    }

    const bool changed = (shift_on != palm_shift_latched_) ||
                         (fn_on != palm_fn_latched_) ||
                         (seq != palm_state_seq_);
    if (!changed) return;

    palm_shift_latched_ = shift_on;
    palm_fn_latched_ = fn_on;
    const bool had_prev = palm_state_seq_ >= 0;
    palm_state_seq_ = seq;
    if (had_prev && !last_mod.empty()) {
        if (find_mode_) {
            const auto space = last_mod.find(' ');
            const std::string label = space == std::string::npos ? last_mod : last_mod.substr(0, space);
            const auto it = std::find(settings_.key_order.begin(), settings_.key_order.end(), label);
            if (it != settings_.key_order.end()) {
                index_ = static_cast<size_t>(it - settings_.key_order.begin());
                find_mode_ = false;
                if (calib_timer_) lv_timer_pause(calib_timer_);
                status_ = "Found: " + label;
                refresh();
                return;
            }
        } else {
            ++test_event_count_;
            last_key_name_ = last_mod;
        }
    }
    refresh();
}

void AppleScreen::calib_timer_cb(lv_timer_t* timer) {
    auto* screen = static_cast<AppleScreen*>(lv_timer_get_user_data(timer));
    if (screen) {
        if (screen->calib_mode_) {
            screen->poll_calibration();
        } else if (screen->test_mode_ || screen->find_mode_) {
            screen->poll_bridge_state();
        }
    }
}

void AppleScreen::handle_key_release(uint32_t) {
    if (test_mode_) {
        refresh();
    }
}

bool AppleScreen::handle_key(uint32_t key, bool long_pressed) {
    if (long_pressed) return false;
    if (test_mode_) {
        if (key == LV_KEY_ESC) {
            test_mode_ = false;
            if (calib_timer_) {
                lv_timer_pause(calib_timer_);
            }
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
            } else if (key == LV_KEY_ENTER) {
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

    const uint32_t lower = (key >= 'A' && key <= 'Z') ? (key + ('a' - 'A')) : key;

    if (find_mode_) {
        if (key == LV_KEY_ESC) {
            find_mode_ = false;
            if (calib_timer_) lv_timer_pause(calib_timer_);
            status_ = "Find cancelled";
            refresh();
            return true;
        }
        const std::string target_code = key_to_linux_name(key);
        bool found = false;
        if (!target_code.empty()) {
            const auto& active_table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
            for (size_t i = 0; i < settings_.key_order.size(); ++i) {
                const auto& label = settings_.key_order[i];
                const auto it = active_table.find(label);
                if (it != active_table.end() && it->second == target_code) {
                    index_ = i;
                    status_ = "Found: " + label;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (size_t i = 0; i < settings_.key_order.size(); ++i) {
                    const auto& label = settings_.key_order[i];
                    const auto it = settings_.base.find(label);
                    if (it != settings_.base.end() && it->second == target_code) {
                        index_ = i;
                        status_ = "Found: " + label;
                        found = true;
                        break;
                    }
                }
            }
        }
        find_mode_ = false;
        if (calib_timer_) lv_timer_pause(calib_timer_);
        if (!found) {
            status_ = std::string("Not mapped: ") + platform::describe_key(key);
        }
        refresh();
        return true;
    }

    if (calib_mode_) {
        if (key == LV_KEY_ESC) {
            stop_calibration(false);
            return true;
        }
        if (key == LV_KEY_ENTER) {
            stop_calibration(true);
            return true;
        }
        if (key == LV_KEY_UP || lower == 'w') {
            index_ = (index_ + settings_.key_order.size() - 1) % settings_.key_order.size();
            begin_calib_key();
            refresh();
            return true;
        }
        if (key == LV_KEY_DOWN || lower == 's') {
            index_ = (index_ + 1) % settings_.key_order.size();
            begin_calib_key();
            refresh();
            return true;
        }
        if (lower == 'r') {
            begin_calib_key();
            refresh();
            return true;
        }
        if (key == '\t') {
            calib_append_mode_ = !calib_append_mode_;
            refresh();
            return true;
        }
        return true;
    }

    if (key == LV_KEY_ESC) {
        if (!status_.empty() || layer_fn_ || layer_actions_) {
            status_.clear();
            layer_fn_ = false;
            layer_actions_ = false;
            refresh();
            return true;
        }
        return false;
    }
    if (lower == 't') {
        test_mode_ = true;
        palm_state_seq_ = -1;
        if (!calib_timer_) {
            calib_timer_ = lv_timer_create(calib_timer_cb, 100, this);
        } else {
            lv_timer_resume(calib_timer_);
        }
        poll_bridge_state();
        refresh();
        return true;
    }
    if (lower == 'c') {
        start_calibration(false);
        return true;
    }
    if (lower == 'l') {
        start_calibration(true);
        return true;
    }
    if (lower == 'b') {
        std::string msg;
        if (bridge_running_) {
            platform::stop_bridge(&msg);
        } else {
            platform::start_bridge(&msg);
        }
        platform::reopen_key_input();
        bridge_running_ = platform::is_bridge_running();
        status_ = msg;
        refresh();
        return true;
    }
    status_.clear();
    if (key == LV_KEY_UP || lower == 'w') {
        index_ = (index_ + settings_.key_order.size() - 1) % settings_.key_order.size();
    } else if (key == LV_KEY_DOWN || lower == 's') {
        index_ = (index_ + 1) % settings_.key_order.size();
    } else if (key == '\t') {
        layer_actions_ = false;
        layer_fn_ = !layer_fn_;
    } else if (lower == 'x') {
        layer_actions_ = !layer_actions_;
    } else if (key == LV_KEY_ENTER || lower == 'e') {
        std::string error;
        saved_ = settings_.save(&error);
        status_ = saved_ ? "Saved keymap" : "Save failed: " + error;
    } else if (key == LV_KEY_LEFT || lower == 'a' || key == LV_KEY_RIGHT || lower == 'd') {
        const auto& label = settings_.key_order[index_];
        auto& table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
        auto& value = table[label];
        static const std::vector<std::string> choices = {
            "", "KEY_A", "KEY_B", "KEY_C", "KEY_D", "KEY_E", "KEY_F", "KEY_G", "KEY_H", "KEY_I",
            "KEY_J", "KEY_K", "KEY_L", "KEY_M", "KEY_N", "KEY_O", "KEY_P", "KEY_Q", "KEY_R", "KEY_S",
            "KEY_T", "KEY_U", "KEY_V", "KEY_W", "KEY_X", "KEY_Y", "KEY_Z", "KEY_1", "KEY_2", "KEY_3",
            "KEY_4", "KEY_5", "KEY_6", "KEY_7", "KEY_8", "KEY_9", "KEY_0", "KEY_SPACE", "KEY_ENTER",
            "KEY_TAB", "KEY_BACKSPACE", "KEY_ESC", "KEY_LEFT", "KEY_DOWN", "KEY_UP", "KEY_RIGHT", "KEY_HOME", "KEY_END",
            "KEY_PAGEUP", "KEY_PAGEDOWN", "KEY_DELETE", "KEY_EQUAL", "KEY_RIGHTBRACE", "KEY_MINUS", "KEY_COMMA", "KEY_DOT",
            "chord:KEY_LEFTCTRL+KEY_C", "chord:KEY_LEFTCTRL+KEY_V", "chord:KEY_LEFTCTRL+KEY_X",
            "chord:KEY_LEFTCTRL+KEY_Z", "chord:KEY_LEFTMETA+KEY_E", "chord:KEY_LEFTMETA+KEY_SPACE"
        };
        auto it = std::find(choices.begin(), choices.end(), value);
        if (key == LV_KEY_LEFT || lower == 'a') {
            if (it == choices.begin() || it == choices.end()) value = choices.back();
            else value = *(it - 1);
        } else {
            value = (it == choices.end() || it + 1 == choices.end()) ? choices.front() : *(it + 1);
        }
    } else if (lower == 'f') {
        find_mode_ = true;
        palm_state_seq_ = -1;
        if (!calib_timer_) {
            calib_timer_ = lv_timer_create(calib_timer_cb, 100, this);
        } else {
            lv_timer_resume(calib_timer_);
        }
        poll_bridge_state();
        refresh();
        return true;
    } else if (lower == 'm') {
        settings_.shift_mode = settings_.shift_mode == "oneshot" ? "toggle" : "oneshot";
    } else if (lower == 'n') {
        settings_.fn_mode = settings_.fn_mode == "oneshot" ? "toggle" : "oneshot";
    } else if (lower == 'r') {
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
        const auto mods = platform::current_modifiers();
        std::string active;
        auto add_mod = [&](bool on, const char* name) {
            if (!on) return;
            if (!active.empty()) active += ' ';
            active += name;
        };
        add_mod(mods.shift || palm_shift_latched_, "[SHIFT]");
        add_mod(mods.fn || palm_fn_latched_, "[FN]");
        add_mod(mods.ctrl, "[CTRL]");
        add_mod(mods.alt, "[ALT]");
        add_mod(mods.meta, "[META]");
        add_mod(mods.caps_lock, "[CAPS]");
        const std::string mod_line = "Mods: " + (active.empty() ? "none" : active);
        lv_label_set_text(help_, mod_line.c_str());
        return;
    }

    lv_obj_add_flag(test_area_, LV_OBJ_FLAG_HIDDEN);

    if (find_mode_) {
        lv_label_set_text(title_, "FIND KEY  (ESC cancel)");
        lv_label_set_text(detail_, "Press any key to jump to it...");
        lv_label_set_text(help_, "Works with Palm IR or Cardputer keys");
        return;
    }

    if (calib_mode_) {
        const auto& label = settings_.key_order[index_];
        lv_label_set_text_fmt(title_, "%s  %s  [%u/%u] (%u done)",
                              calib_append_mode_ ? "LEARN+" : "CALIB",
                              label.c_str(),
                              static_cast<unsigned>(index_ + 1),
                              static_cast<unsigned>(settings_.key_order.size()),
                              static_cast<unsigned>(calib_results_.size()));
        if (calib_pause_until_ != 0) {
            lv_label_set_text_fmt(detail_, "%s %s!  Next: %s...",
                                  calib_append_mode_ ? "Added" : "Saved",
                                  calib_saved_key_.c_str(),
                                  label.c_str());
            lv_label_set_text(help_, "Pause — release previous key\nTab add/replace  Enter save  ESC exit");
            return;
        }
        std::string dots;
        for (size_t i = 0; i < kCalibTargetTaps; ++i) {
            if (i > 0) dots += ' ';
            dots += (i < calib_current_taps_.size()) ? "●" : "○";
        }
        lv_label_set_text_fmt(detail_, "Tap Palm key %ux:  %s  (%u/%u)",
                              static_cast<unsigned>(kCalibTargetTaps),
                              dots.c_str(),
                              static_cast<unsigned>(calib_current_taps_.size()),
                              static_cast<unsigned>(kCalibTargetTaps));
        const std::string line1 = calib_last_burst_.empty()
                                      ? (calib_append_mode_ ? "Add mode: appends to existing" : "Replace mode: overwrites key")
                                      : ("Last: " + calib_last_burst_);
        const std::string help_text = line1 + "\nTab mode  Up/Dn skip  Enter save  ESC";
        lv_label_set_text(help_, help_text.c_str());
        return;
    }

    const auto& label = settings_.key_order[index_];
    const auto& table = layer_actions_ ? settings_.actions : (layer_fn_ ? settings_.fn : settings_.base);
    const auto found = table.find(label);
    const std::string value = found == table.end() ? "" : found->second;
    lv_label_set_text_fmt(title_, "%s  %s  [%u/%u]", layer_actions_ ? "ACTION" : (layer_fn_ ? "FN" : "BASE"), label.c_str(),
                          static_cast<unsigned>(index_ + 1), static_cast<unsigned>(settings_.key_order.size()));
    lv_label_set_text_fmt(detail_, "Emits: %s", value.empty() ? "(disabled)" : value.c_str());
    const std::string line1 = status_.empty()
                                  ? (std::string("Bridge: ") + (bridge_running_ ? "ON" : "OFF") +
                                     "  Shift: " + settings_.shift_mode +
                                     "  Fn: " + settings_.fn_mode)
                                  : status_;
    const std::string modes = line1 +
                              "\nF Find  T Test  C Calib  L Learn+  B Bridge"
                              "\nTab Layer  X Action  M Shift  N Fn  R Reload  Ent Save";
    lv_label_set_text(help_, modes.c_str());
}

} // namespace screen
