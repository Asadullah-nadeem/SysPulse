#include "syspulse/services.hpp"

#include <algorithm>
#include <sstream>
#include <unordered_map>

namespace syspulse {

namespace {

std::string classify_service(const std::string& unit) {
    std::string u = to_lower(unit);
    static const std::vector<std::string> essential = {
        "dbus", "systemd-", "networkmanager", "gdm", "polkit", "accounts-daemon",
        "rtkit-daemon", "udisksd", "upower", "power-profiles-daemon", "rsyslog",
        "chrony", "pipewire", "wireplumber", "gnome-", "xdg-"
    };
    for (const auto& e : essential) {
        if (u.find(e) != std::string::npos) return "essential";
    }

    static const std::vector<std::string> heavy_dev = {
        "mysql", "mariadb", "postgresql", "redis", "mongo", "docker", "containerd",
        "nginx", "apache2", "php", "ollama", "jenkins", "elasticsearch", "kafka"
    };
    for (const auto& h : heavy_dev) {
        if (u.find(h) != std::string::npos) return "heavy-dev";
    }

    static const std::vector<std::string> optional_bg = {
        "anydesk", "teamviewer", "cups", "bluetooth", "modemmanager",
        "avahi-daemon", "geoclue", "switcheroo-control", "whoopsie", "apport"
    };
    for (const auto& o : optional_bg) {
        if (u.find(o) != std::string::npos) return "optional-bg";
    }

    return "other";
}

void parse_services_for_scope(const std::string& scope, std::vector<ServiceInfo>& out) {
    std::string flag = (scope == "user") ? "--user " : "";
    auto res = run_shell("systemctl " + flag + "list-units --type=service --state=running --no-legend --no-pager 2>/dev/null");
    if (res.exit_code != 0) return;

    std::vector<std::string> unit_names;
    for (const auto& line : split_lines(res.output)) {
        std::string trimmed = trim(line);
        if (trimmed.empty()) continue;
        std::istringstream iss(trimmed);
        ServiceInfo s;
        s.scope = scope;
        if (!(iss >> s.unit >> s.active_state >> s.active_state >> s.sub_state)) {
            // Standard columns: UNIT LOAD ACTIVE SUB DESCRIPTION...
            continue;
        }
        std::string desc;
        std::getline(iss, desc);
        s.description = trim(desc);
        s.category = classify_service(s.unit);
        unit_names.push_back(s.unit);
        out.push_back(std::move(s));
    }

    if (unit_names.empty()) return;

    // Fetch MainPID, MemoryCurrent, UnitFileState in one batched systemctl show call
    std::string cmd = "systemctl " + flag + "show";
    for (const auto& u : unit_names) {
        if (is_valid_identifier(u)) cmd += " " + u;
    }
    cmd += " -p Id -p MainPID -p MemoryCurrent -p UnitFileState 2>/dev/null";
    auto show_res = run_shell(cmd);

    std::unordered_map<std::string, size_t> index_by_unit;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].scope == scope) index_by_unit[out[i].unit] = i;
    }

    std::string cur_id;
    int cur_pid = 0;
    uint64_t cur_mem = 0;
    std::string cur_state;

    auto flush = [&]() {
        if (!cur_id.empty()) {
            auto it = index_by_unit.find(cur_id);
            if (it != index_by_unit.end()) {
                out[it->second].main_pid = cur_pid;
                out[it->second].memory_kb = cur_mem / 1024ULL;
                out[it->second].unit_file_state = cur_state;
            }
        }
        cur_id.clear();
        cur_pid = 0;
        cur_mem = 0;
        cur_state.clear();
    };

    for (const auto& line : split_lines(show_res.output)) {
        if (trim(line).empty()) {
            flush();
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        if (k == "Id") cur_id = v;
        else if (k == "MainPID") cur_pid = std::atoi(v.c_str());
        else if (k == "MemoryCurrent") {
            if (v != "[not set]" && v != "infinity") {
                cur_mem = std::strtoull(v.c_str(), nullptr, 10);
            }
        } else if (k == "UnitFileState") {
            cur_state = v;
        }
    }
    flush();
}

} // namespace

std::vector<ServiceInfo> list_running_services() {
    std::vector<ServiceInfo> services;
    parse_services_for_scope("system", services);
    parse_services_for_scope("user", services);

    std::sort(services.begin(), services.end(), [](const ServiceInfo& a, const ServiceInfo& b) {
        auto rank = [](const std::string& cat) {
            if (cat == "heavy-dev") return 0;
            if (cat == "optional-bg") return 1;
            if (cat == "other") return 2;
            return 3;
        };
        int ra = rank(a.category), rb = rank(b.category);
        if (ra != rb) return ra < rb;
        return a.memory_kb > b.memory_kb;
    });

    return services;
}

CommandResult control_service(const std::string& unit,
                              const std::string& scope,
                              const std::string& action,
                              bool gui_pkexec) {
    if (!is_valid_identifier(unit)) {
        return { -1, "Invalid service unit name: " + unit };
    }
    auto run_sc = [&](const std::vector<std::string>& subargs) -> CommandResult {
        std::vector<std::string> args;
        args.reserve(subargs.size() + 2);
        args.push_back("systemctl");
        if (scope == "user") args.push_back("--user");
        args.insert(args.end(), subargs.begin(), subargs.end());
        if (scope == "user") return run_argv(args);
        return run_privileged(args, gui_pkexec);
    };

    if (action == "start") return run_sc({"start", unit});
    if (action == "stop") return run_sc({"stop", unit});
    if (action == "enable") return run_sc({"enable", unit});
    if (action == "disable") return run_sc({"disable", unit});
    if (action == "stop-disable") return run_sc({"disable", "--now", unit});
    return { -1, "Unknown service action: " + action };
}

} // namespace syspulse
