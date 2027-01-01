#include "syspulse/common.hpp"
#include "syspulse/db.hpp"
#include "syspulse/metrics.hpp"
#include "syspulse/packages.hpp"
#include "syspulse/services.hpp"
#include "syspulse/system_extras.hpp"

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <termios.h>
#include <unistd.h>

namespace {

std::string prompt_password(const std::string& label) {
    std::cout << label << std::flush;
    termios oldt{};
    bool tty = isatty(STDIN_FILENO);
    if (tty) {
        tcgetattr(STDIN_FILENO, &oldt);
        termios newt = oldt;
        newt.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &newt);
    }
    std::string pwd;
    std::getline(std::cin, pwd);
    if (tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
        std::cout << "\n";
    }
    return pwd;
}

void print_help() {
    std::cout <<
R"(SysPulse v1.0.0 — Linux System Optimizer, Software Auditor & Live Monitor (GUI + CLI)

Usage:
  syspulse [command] [options]

GUI Mode & Top Bar:
  gui | --gui | -g | ui [--tab N]
                                 Open or focus the SysPulse GUI Dashboard & Top Bar widget
                                 (Tab 0=Live Health, 1=Software/Duplicates, 2=Services, 3=Logs)

CLI System & Monitoring:
  status                         Show live RAM, CPU, overlap score, and top processes

Software & Bloatware Audit:
  scan                           Full audit of APT, Snap, Flatpak, local binaries, duplicates, unused
  list [--source S] [--unused] [--duplicates]
                                 List installed packages with filters (S = apt|snap|flatpak|local-bin)
  duplicates                     Show duplicate ("double-installed") packages & runtime stacks
  unused [--days N]              Show packages unused for >= N days (default: 14)

Package Management:
  install <source> <pkg>         Install package via apt, snap, or flatpak
  uninstall <source> <pkg>       Uninstall package via apt, snap, flatpak, or local-bin
  update [source pkg | all]      Update a specific package or all ecosystems

Background Services & System Controls:
  services                       List running systemd services grouped by impact & RAM usage
  service <action> <unit> [--user]
                                 Control service (start|stop|enable|disable|stop-disable)
  cron [list | add <sched> <cmd> | toggle <id> | delete <id>]
                                 List or manage user/system cron jobs
  startup                        List autostart desktop applications
  storage                        Audit cache, trash, apt archives & journal sizes

User Profile & Auth:
  register <username> [--email E] [--role R] [--password P]
  login <username> [--password P]
  logout
  whoami

Info & License:
  logs [--daemon] [--lines N]    Show action or daemon log file path and entries
  license                        Show MIT & third-party license notice
  --version | -v                 Show version
)";
}

int cmd_status(syspulse::Database& db) {
    auto user = db.current_user();
    auto m = syspulse::collect_metrics(nullptr, 8);
    auto usage = db.load_app_usage();
    auto audit = syspulse::audit_installed_software(usage, 14);
    auto svcs = syspulse::list_running_services();

    int heavy_svcs = 0;
    for (const auto& s : svcs) {
        if (s.category == "heavy-dev" || s.category == "optional-bg") heavy_svcs++;
    }

    std::cout << "=== SysPulse System Health ===\n";
    if (user.has_value()) {
        std::cout << "Profile  : " << user->username << " (" << user->role << ")\n";
    } else {
        std::cout << "Profile  : Guest (run 'syspulse register <user>' or 'syspulse login <user>')\n";
    }

    std::cout << std::fixed << std::setprecision(1);
    std::cout << "CPU      : " << m.cpu_pct << "% (" << m.cpu_cores << " cores, load "
              << m.load_1m << " / " << m.load_5m << ")\n";
    std::cout << "RAM      : " << syspulse::format_kb(m.ram_used_kb) << " / "
              << syspulse::format_kb(m.ram_total_kb) << " (" << m.ram_used_pct << "%)\n";
    std::cout << "Swap     : " << syspulse::format_kb(m.swap_used_kb) << " / "
              << syspulse::format_kb(m.swap_total_kb) << "\n";
    std::cout << "Overlap  : " << m.overlap_score << "/100 "
              << (m.is_overlapping ? "[OVERLAPPING / CONTENTION]" : "[Healthy]") << "\n";
    for (const auto& r : m.overlap_reasons) {
        std::cout << "  ! " << r << "\n";
    }

    std::cout << "\nSoftware : " << audit.packages.size() << " tracked ("
              << audit.apt_count << " apt, " << audit.snap_count << " snap, "
              << audit.flatpak_count << " flatpak, " << audit.local_bin_count << " local-bin)\n";
    std::cout << "Alerts   : " << audit.duplicates.size() << " duplicate groups, "
              << audit.unused_packages.size() << " unused packages ("
              << syspulse::format_kb(audit.reclaimable_unused_kb) << " reclaimable), "
              << heavy_svcs << " heavy/optional background services running\n";

    std::cout << "\nTop RAM Processes:\n";
    for (const auto& p : m.top_processes) {
        std::cout << "  PID " << std::setw(7) << p.pid << "  "
                  << std::left << std::setw(22) << p.name << std::right
                  << "  " << std::setw(10) << syspulse::format_kb(p.rss_kb) << "\n";
    }
    return 0;
}

int cmd_scan(syspulse::Database& db, int days) {
    auto usage = db.load_app_usage();
    auto audit = syspulse::audit_installed_software(usage, days);
    std::cout << "=== SysPulse Software Audit ===\n";
    std::cout << "APT (manual) : " << audit.apt_count << "\n";
    std::cout << "Snap         : " << audit.snap_count << "\n";
    std::cout << "Flatpak      : " << audit.flatpak_count << "\n";
    std::cout << "Local Bins   : " << audit.local_bin_count << "\n";
    std::cout << "Duplicates   : " << audit.duplicates.size() << " groups\n";
    std::cout << "Unused (>=" << days << "d): " << audit.unused_packages.size()
              << " (" << syspulse::format_kb(audit.reclaimable_unused_kb) << ")\n";
    return 0;
}

int cmd_duplicates(syspulse::Database& db) {
    auto usage = db.load_app_usage();
    auto audit = syspulse::audit_installed_software(usage, 14);
    if (audit.duplicates.empty()) {
        std::cout << "No duplicate packages detected.\n";
        return 0;
    }
    int64_t now = syspulse::now_epoch();
    std::cout << "=== Duplicate / Multi-Source Software (" << audit.duplicates.size() << " groups) ===\n";
    for (const auto& grp : audit.duplicates) {
        std::cout << "\n[" << grp.canonical_name << "]\n";
        for (const auto& e : grp.entries) {
            std::cout << "  - " << std::left << std::setw(26) << e.name
                      << " source=" << std::setw(10) << e.source
                      << " size=" << std::setw(10) << syspulse::format_kb(e.size_kb)
                      << " last_used=" << syspulse::format_age_days(e.last_used_ts, now) << "\n";
        }
    }
    return 0;
}

int cmd_unused(syspulse::Database& db, int days) {
    auto usage = db.load_app_usage();
    auto audit = syspulse::audit_installed_software(usage, days);
    int64_t now = syspulse::now_epoch();
    std::cout << "=== Unused Software (>= " << days << " days idle, "
              << audit.unused_packages.size() << " items, "
              << syspulse::format_kb(audit.reclaimable_unused_kb) << " total) ===\n";
    for (const auto& e : audit.unused_packages) {
        std::cout << "  " << std::left << std::setw(28) << e.name
                  << " [" << std::setw(9) << e.source << "] "
                  << std::setw(10) << syspulse::format_kb(e.size_kb)
                  << " last=" << syspulse::format_age_days(e.last_used_ts, now);
        if (e.is_duplicate) std::cout << " [DUP]";
        std::cout << "\n";
    }
    return 0;
}

int cmd_list(syspulse::Database& db, const std::string& src_filter, bool only_unused, bool only_dup) {
    auto usage = db.load_app_usage();
    auto audit = syspulse::audit_installed_software(usage, 14);
    int64_t now = syspulse::now_epoch();
    int shown = 0;
    for (const auto& e : audit.packages) {
        if (!src_filter.empty() && e.source != src_filter) continue;
        if (only_unused && !e.is_unused) continue;
        if (only_dup && !e.is_duplicate) continue;
        std::cout << std::left << std::setw(28) << e.name
                  << " " << std::setw(10) << e.source
                  << " " << std::setw(18) << e.version.substr(0, 17)
                  << " " << std::setw(10) << syspulse::format_kb(e.size_kb)
                  << " " << std::setw(8) << e.usage_status
                  << " " << syspulse::format_age_days(e.last_used_ts, now);
        if (e.is_duplicate) std::cout << " [DUP]";
        std::cout << "\n";
        shown++;
    }
    std::cout << "Total shown: " << shown << "\n";
    return 0;
}

int cmd_services() {
    auto svcs = syspulse::list_running_services();
    std::cout << "=== Running Background Services (" << svcs.size() << ") ===\n";
    for (const auto& s : svcs) {
        std::cout << "  " << std::left << std::setw(32) << s.unit
                  << " [" << std::setw(11) << s.category << "] "
                  << std::setw(7) << s.scope
                  << " RAM=" << std::setw(10) << syspulse::format_kb(s.memory_kb)
                  << " boot=" << std::setw(9) << s.unit_file_state
                  << "\n";
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h" || std::string(argv[1]) == "help")) {
        print_help();
        return 0;
    }
    if (argc >= 2 && (std::string(argv[1]) == "--version" || std::string(argv[1]) == "-v")) {
        std::cout << "SysPulse v1.0.0 (MIT License)\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "license") {
        std::cout << "SysPulse v1.0.0 — MIT License\n"
                  << "Bundled UI: Bootstrap 5.3.3 (MIT License)\n"
                  << "Libraries : SQLite3 (Public Domain), OpenSSL (Apache-2.0), GTK3/WebKitGTK (LGPL)\n";
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "logs") {
        bool daemon = false;
        size_t lines = 50;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--daemon") daemon = true;
            else if (a == "--lines" && i + 1 < argc) lines = static_cast<size_t>(std::max(1, std::atoi(argv[++i])));
        }
        std::string p = daemon ? syspulse::daemon_log_path() : syspulse::action_log_path();
        std::cout << "Log file: " << p << "\n---\n";
        std::string content = syspulse::read_log_tail(p, lines);
        std::cout << (content.empty() ? "(empty)\n" : content + "\n");
        return 0;
    }

    syspulse::Database db(syspulse::db_path());
    if (!db.is_open()) {
        std::cerr << "Database error: " << db.last_error() << "\n";
        return 1;
    }

    std::string cmd = (argc >= 2) ? argv[1] : "status";

    if (cmd == "status") return cmd_status(db);

    if (cmd == "ui" || cmd == "gui" || cmd == "--gui" || cmd == "-g") {
        if (!syspulse::command_exists("syspulse-bar")) {
            std::cerr << "syspulse-bar binary not found on PATH.\n";
            return 1;
        }
        std::string extra = "--open";
        for (int i = 2; i + 1 < argc; ++i) {
            if (std::string(argv[i]) == "--tab") {
                int tab = std::atoi(argv[i + 1]);
                extra += " --tab " + std::to_string(tab);
            }
        }
        std::string launch_cmd = "setsid syspulse-bar " + extra + " </dev/null >/dev/null 2>&1 &";
        int rc = std::system(launch_cmd.c_str());
        (void)rc;
        std::cout << "SysPulse GUI Dashboard opened (also docked in Top Bar).\n";
        return 0;
    }

    if (cmd == "scan") {
        int days = 14;
        for (int i = 2; i + 1 < argc; ++i) {
            if (std::string(argv[i]) == "--days") days = std::max(1, std::atoi(argv[i + 1]));
        }
        return cmd_scan(db, days);
    }

    if (cmd == "duplicates") return cmd_duplicates(db);

    if (cmd == "unused") {
        int days = 14;
        for (int i = 2; i + 1 < argc; ++i) {
            if (std::string(argv[i]) == "--days") days = std::max(1, std::atoi(argv[i + 1]));
        }
        return cmd_unused(db, days);
    }

    if (cmd == "list") {
        std::string src;
        bool unused = false, dup = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--source" && i + 1 < argc) src = argv[++i];
            else if (a == "--unused") unused = true;
            else if (a == "--duplicates") dup = true;
        }
        return cmd_list(db, src, unused, dup);
    }

    if (cmd == "services") return cmd_services();

    if (cmd == "cron") {
        std::string sub = (argc >= 3) ? argv[2] : "list";
        if (sub == "add" && argc >= 5) {
            auto r = syspulse::add_user_cron_job(argv[3], argv[4]);
            std::cout << r.output << "\n";
            return r.exit_code;
        }
        if (sub == "toggle" && argc >= 4) {
            auto r = syspulse::toggle_user_cron_job(std::atoi(argv[3]));
            std::cout << r.output << "\n";
            return r.exit_code;
        }
        if (sub == "delete" && argc >= 4) {
            auto r = syspulse::delete_user_cron_job(std::atoi(argv[3]));
            std::cout << r.output << "\n";
            return r.exit_code;
        }
        auto jobs = syspulse::list_cron_jobs();
        std::cout << "=== Cron Jobs (" << jobs.size() << ") ===\n";
        for (const auto& j : jobs) {
            std::cout << "  [" << std::setw(2) << j.id << "] "
                      << std::left << std::setw(7) << j.scope
                      << std::setw(18) << j.schedule << " "
                      << (j.enabled ? "[ON]  " : "[OFF] ")
                      << j.command << " (" << j.source << ")\n";
        }
        return 0;
    }

    if (cmd == "startup") {
        auto apps = syspulse::list_startup_apps();
        std::cout << "=== Startup Applications (" << apps.size() << ") ===\n";
        for (const auto& a : apps) {
            std::cout << "  " << (a.enabled ? "[ON]  " : "[OFF] ")
                      << std::left << std::setw(28) << a.name
                      << " (" << a.filename << ", " << a.scope << ")\n";
        }
        return 0;
    }

    if (cmd == "storage") {
        auto items = syspulse::audit_storage_targets();
        std::cout << "=== Storage & Cache Audit ===\n";
        for (const auto& st : items) {
            std::cout << "  " << std::left << std::setw(30) << st.label
                      << " " << std::setw(12) << syspulse::format_kb(st.size_kb)
                      << " (" << st.path << ")\n";
        }
        return 0;
    }

    if (cmd == "install" && argc >= 4) {
        auto r = syspulse::install_package(argv[2], argv[3], false);
        std::cout << r.output << "\n";
        return r.exit_code;
    }

    if (cmd == "uninstall" && argc >= 4) {
        auto r = syspulse::uninstall_package(argv[2], argv[3], false);
        std::cout << r.output << "\n";
        return r.exit_code;
    }

    if (cmd == "update") {
        if (argc >= 3 && std::string(argv[2]) == "all") {
            auto r = syspulse::update_all_packages(false);
            std::cout << r.output << "\n";
            return r.exit_code;
        }
        if (argc >= 4) {
            auto r = syspulse::update_package(argv[2], argv[3], false);
            std::cout << r.output << "\n";
            return r.exit_code;
        }
    }

    if (cmd == "service" && argc >= 4) {
        std::string action = argv[2];
        std::string unit = argv[3];
        std::string scope = "system";
        for (int i = 4; i < argc; ++i) {
            if (std::string(argv[i]) == "--user") scope = "user";
        }
        auto r = syspulse::control_service(unit, scope, action, false);
        std::cout << r.output << "\n";
        return r.exit_code;
    }

    if (cmd == "register" && argc >= 3) {
        std::string user = argv[2];
        std::string email, role = "developer", pwd;
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--email" && i + 1 < argc) email = argv[++i];
            else if (a == "--role" && i + 1 < argc) role = argv[++i];
            else if (a == "--password" && i + 1 < argc) pwd = argv[++i];
        }
        if (pwd.empty()) pwd = prompt_password("New Password: ");
        std::string err;
        if (!db.register_user(user, pwd, email, role, err)) {
            std::cerr << "Registration failed: " << err << "\n";
            return 1;
        }
        std::cout << "Registered and logged in as '" << user << "' (" << role << ").\n";
        return 0;
    }

    if (cmd == "login" && argc >= 3) {
        std::string user = argv[2];
        std::string pwd;
        for (int i = 3; i + 1 < argc; ++i) {
            if (std::string(argv[i]) == "--password") pwd = argv[++i];
        }
        if (pwd.empty()) pwd = prompt_password("Password: ");
        std::string err;
        if (!db.login_user(user, pwd, err)) {
            std::cerr << "Login failed: " << err << "\n";
            return 1;
        }
        std::cout << "Logged in as '" << user << "'.\n";
        return 0;
    }

    if (cmd == "logout") {
        db.logout_user();
        std::cout << "Logged out.\n";
        return 0;
    }

    if (cmd == "whoami") {
        auto u = db.current_user();
        if (!u.has_value()) {
            std::cout << "Not logged in (guest).\n";
            return 1;
        }
        std::cout << u->username << " (" << u->role << ")";
        if (!u->email.empty()) std::cout << " <" << u->email << ">";
        std::cout << "\n";
        return 0;
    }

    print_help();
    return 1;
}
