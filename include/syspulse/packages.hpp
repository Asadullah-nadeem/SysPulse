#pragma once

#include "syspulse/common.hpp"
#include "syspulse/db.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace syspulse {

struct InstalledPackage {
    std::string name;
    std::string source;      // "apt", "snap", "flatpak", "local-bin"
    std::string version;
    std::string summary;
    std::string binary_path;
    uint64_t size_kb = 0;
    int64_t last_used_ts = 0;
    bool is_running = false;
    bool is_duplicate = false;
    std::string duplicate_group;
    bool is_unused = false;
    std::string usage_status; // "active", "recent", "unused", "unknown"
};

struct DuplicateGroup {
    std::string canonical_name;
    std::vector<InstalledPackage> entries;
};

struct SoftwareAudit {
    std::vector<InstalledPackage> packages;
    std::vector<DuplicateGroup> duplicates;
    std::vector<InstalledPackage> unused_packages;
    int apt_count = 0;
    int snap_count = 0;
    int flatpak_count = 0;
    int local_bin_count = 0;
    uint64_t reclaimable_unused_kb = 0;
};

std::string normalize_package_key(const std::string& name);

SoftwareAudit audit_installed_software(
    const std::unordered_map<std::string, AppUsageRecord>& usage_db,
    int unused_threshold_days = 14);

CommandResult install_package(const std::string& source, const std::string& name, bool gui_pkexec);
CommandResult uninstall_package(const std::string& source, const std::string& name, bool gui_pkexec);
CommandResult update_package(const std::string& source, const std::string& name, bool gui_pkexec);
CommandResult update_all_packages(bool gui_pkexec);

} // namespace syspulse
