#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace syspulse {

struct CommandResult {
    int exit_code = -1;
    std::string output;
};

std::string home_dir();
std::string data_dir();
std::string config_dir();
std::string log_dir();
std::string action_log_path();
std::string daemon_log_path();
std::string db_path();
std::string ui_assets_dir();
std::string app_icon_path();
bool ensure_dir(const std::string& path);

bool append_log_file(const std::string& path, const std::string& level, const std::string& message);
bool append_structured_log(const std::string& path,
                           const std::string& level,
                           const std::string& category,
                           const std::string& source,
                           const std::string& message);
std::string read_log_tail(const std::string& path, size_t max_lines = 200);
bool clear_log_file(const std::string& path);

std::string trim(const std::string& s);
std::string to_lower(const std::string& s);
std::string json_escape(const std::string& s);
std::vector<std::string> split_lines(const std::string& s);
std::vector<std::string> split_ws(const std::string& s);
std::string join(const std::vector<std::string>& items, const std::string& sep);

std::string format_kb(uint64_t kb);
std::string format_bytes(uint64_t bytes);
std::string format_age_days(int64_t epoch_sec, int64_t now_sec);

bool is_valid_identifier(const std::string& name);
bool command_exists(const std::string& bin);

CommandResult run_shell(const std::string& cmd);
CommandResult run_argv(const std::vector<std::string>& args);
CommandResult run_privileged(const std::vector<std::string>& args, bool prefer_gui_pkexec);

int64_t now_epoch();

} // namespace syspulse
