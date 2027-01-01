#pragma once

#include "syspulse/common.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace syspulse {

struct CronJobEntry {
    int id = 0;
    std::string scope;    // "user" or "system"
    std::string schedule; // e.g. "*/5 * * * *" or "@reboot"
    std::string command;
    std::string source;   // "user-crontab", "/etc/cron.d/...", "systemd-timer"
    bool enabled = true;
};

struct StartupAppEntry {
    std::string filename;
    std::string name;
    std::string exec_cmd;
    std::string comment;
    std::string scope; // "user" or "system"
    bool enabled = true;
};

struct StorageTarget {
    std::string id;
    std::string label;
    std::string path;
    uint64_t size_kb = 0;
    bool requires_root = false;
    std::string description;
};

std::vector<CronJobEntry> list_cron_jobs();
CommandResult add_user_cron_job(const std::string& schedule, const std::string& command);
CommandResult toggle_user_cron_job(int id);
CommandResult delete_user_cron_job(int id);

std::vector<StartupAppEntry> list_startup_apps();
CommandResult toggle_startup_app(const std::string& filename, bool enable);

std::vector<StorageTarget> audit_storage_targets();
CommandResult clean_storage_target(const std::string& id, bool gui_pkexec);

} // namespace syspulse
