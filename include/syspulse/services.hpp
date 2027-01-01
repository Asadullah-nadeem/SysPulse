#pragma once

#include "syspulse/common.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace syspulse {

struct ServiceInfo {
    std::string unit;         // e.g. mysql.service
    std::string scope;        // "system" or "user"
    std::string active_state; // "active"
    std::string sub_state;    // "running"
    std::string unit_file_state; // "enabled", "disabled", "static"
    std::string description;
    std::string category;     // "essential", "heavy-dev", "optional-bg", "other"
    int main_pid = 0;
    uint64_t memory_kb = 0;
};

std::vector<ServiceInfo> list_running_services();
CommandResult control_service(const std::string& unit,
                              const std::string& scope,
                              const std::string& action, // start, stop, enable, disable, stop-disable
                              bool gui_pkexec);

} // namespace syspulse
