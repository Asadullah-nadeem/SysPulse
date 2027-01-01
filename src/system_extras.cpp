#include "syspulse/system_extras.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>

namespace fs = std::filesystem;

namespace syspulse {

namespace {

const char* DISABLED_MARKER = "#SYSPULSE_DISABLED ";

bool is_valid_cron_schedule(const std::string& sched) {
    std::string s = trim(sched);
    if (s.empty() || s.find('\n') != std::string::npos || s.find('\r') != std::string::npos) return false;
    if (s == "@reboot" || s == "@hourly" || s == "@daily" || s == "@weekly" || s == "@monthly" || s == "@yearly") {
        return true;
    }
    auto parts = split_ws(s);
    if (parts.size() != 5) return false;
    for (const auto& p : parts) {
        for (unsigned char c : p) {
            bool ok = std::isdigit(c) || c == '*' || c == '/' || c == ',' || c == '-';
            if (!ok) return false;
        }
    }
    return true;
}

std::vector<std::string> read_raw_user_crontab() {
    auto res = run_shell("crontab -l 2>/dev/null");
    if (res.exit_code != 0) return {};
    return split_lines(res.output);
}

CommandResult write_raw_user_crontab(const std::vector<std::string>& lines) {
    std::string tmp = data_dir() + "/crontab.tmp";
    {
        std::ofstream ofs(tmp, std::ios::trunc);
        if (!ofs.is_open()) return { -1, "Failed to write temporary crontab file" };
        chmod(tmp.c_str(), 0600);
        for (const auto& l : lines) {
            ofs << l << "\n";
        }
    }
    auto res = run_argv({"crontab", tmp});
    std::error_code ec;
    fs::remove(tmp, ec);
    if (res.exit_code == 0 && res.output.empty()) {
        res.output = "Crontab updated successfully.";
    }
    return res;
}

uint64_t dir_size_kb(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return 0;
    uint64_t bytes = 0;
    for (fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
        if (ec) continue;
        if (it->is_regular_file(ec)) {
            uintmax_t sz = it->file_size(ec);
            if (!ec && sz != static_cast<uintmax_t>(-1)) bytes += static_cast<uint64_t>(sz);
        }
    }
    return bytes / 1024ULL;
}

} // namespace

std::vector<CronJobEntry> list_cron_jobs() {
    std::vector<CronJobEntry> out;
    auto lines = read_raw_user_crontab();

    for (size_t i = 0; i < lines.size(); ++i) {
        std::string raw = trim(lines[i]);
        if (raw.empty()) continue;

        bool enabled = true;
        std::string work = raw;
        if (work.rfind(DISABLED_MARKER, 0) == 0) {
            enabled = false;
            work = trim(work.substr(std::char_traits<char>::length(DISABLED_MARKER)));
        } else if (work[0] == '#') {
            continue; // regular comment
        }

        if (work.find('=') != std::string::npos && work[0] != '@' && !std::isdigit(static_cast<unsigned char>(work[0])) && work[0] != '*') {
            continue; // env var like PATH=...
        }

        CronJobEntry c;
        c.id = static_cast<int>(i);
        c.scope = "user";
        c.source = "user-crontab";
        c.enabled = enabled;

        if (work[0] == '@') {
            auto sp = work.find_first_of(" \t");
            if (sp == std::string::npos) continue;
            c.schedule = work.substr(0, sp);
            c.command = trim(work.substr(sp + 1));
        } else {
            std::istringstream iss(work);
            std::string f1, f2, f3, f4, f5;
            if (!(iss >> f1 >> f2 >> f3 >> f4 >> f5)) continue;
            c.schedule = f1 + " " + f2 + " " + f3 + " " + f4 + " " + f5;
            std::string cmd;
            std::getline(iss, cmd);
            c.command = trim(cmd);
        }
        out.push_back(std::move(c));
    }

    // System cron directories (read-only visibility)
    std::error_code ec;
    for (const auto& dir : { "/etc/cron.d", "/etc/cron.daily", "/etc/cron.hourly", "/etc/cron.weekly" }) {
        if (!fs::exists(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            std::string fn = entry.path().filename().string();
            if (fn.empty() || fn[0] == '.') continue;
            CronJobEntry c;
            c.id = -1;
            c.scope = "system";
            c.source = entry.path().string();
            c.schedule = (std::string(dir) == "/etc/cron.d") ? "custom (/etc/cron.d)" : fs::path(dir).filename().string();
            c.command = fn;
            c.enabled = true;
            out.push_back(std::move(c));
        }
    }

    return out;
}

CommandResult add_user_cron_job(const std::string& schedule, const std::string& command) {
    std::string sched = trim(schedule);
    std::string cmd = trim(command);
    if (!is_valid_cron_schedule(sched)) {
        return { -1, "Invalid cron schedule (use 5 fields like '*/10 * * * *' or '@reboot', '@daily')" };
    }
    if (cmd.empty() || cmd.find('\n') != std::string::npos || cmd.find('\r') != std::string::npos) {
        return { -1, "Invalid cron command" };
    }
    auto lines = read_raw_user_crontab();
    lines.push_back(sched + " " + cmd);
    return write_raw_user_crontab(lines);
}

CommandResult toggle_user_cron_job(int id) {
    auto lines = read_raw_user_crontab();
    if (id < 0 || static_cast<size_t>(id) >= lines.size()) {
        return { -1, "Cron job ID out of range" };
    }
    std::string line = trim(lines[static_cast<size_t>(id)]);
    if (line.rfind(DISABLED_MARKER, 0) == 0) {
        lines[static_cast<size_t>(id)] = trim(line.substr(std::char_traits<char>::length(DISABLED_MARKER)));
    } else {
        lines[static_cast<size_t>(id)] = std::string(DISABLED_MARKER) + line;
    }
    return write_raw_user_crontab(lines);
}

CommandResult delete_user_cron_job(int id) {
    auto lines = read_raw_user_crontab();
    if (id < 0 || static_cast<size_t>(id) >= lines.size()) {
        return { -1, "Cron job ID out of range" };
    }
    lines.erase(lines.begin() + id);
    return write_raw_user_crontab(lines);
}

std::vector<StartupAppEntry> list_startup_apps() {
    std::unordered_map<std::string, StartupAppEntry> merged;
    std::error_code ec;

    auto scan_dir = [&](const std::string& dir, const std::string& scope) {
        if (!fs::exists(dir, ec)) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() != ".desktop") continue;
            std::string fn = entry.path().filename().string();
            std::ifstream ifs(entry.path());
            if (!ifs.is_open()) continue;

            StartupAppEntry app;
            app.filename = fn;
            app.scope = scope;
            app.name = fn;
            app.enabled = true;

            std::string line;
            while (std::getline(ifs, line)) {
                if (line.rfind("Name=", 0) == 0 && app.name == fn) app.name = trim(line.substr(5));
                else if (line.rfind("Exec=", 0) == 0) app.exec_cmd = trim(line.substr(5));
                else if (line.rfind("Comment=", 0) == 0) app.comment = trim(line.substr(8));
                else if (line.rfind("Hidden=true", 0) == 0) app.enabled = false;
                else if (line.rfind("X-GNOME-Autostart-enabled=false", 0) == 0) app.enabled = false;
                else if (line.rfind("X-GNOME-Autostart-enabled=true", 0) == 0) app.enabled = true;
            }
            merged[fn] = std::move(app);
        }
    };

    scan_dir("/etc/xdg/autostart", "system");
    scan_dir(home_dir() + "/.config/autostart", "user");

    std::vector<StartupAppEntry> out;
    out.reserve(merged.size());
    for (auto& [k, v] : merged) out.push_back(std::move(v));
    return out;
}

CommandResult toggle_startup_app(const std::string& filename, bool enable) {
    if (!is_valid_identifier(filename)) {
        return { -1, "Invalid desktop filename: " + filename };
    }
    std::string user_dir = home_dir() + "/.config/autostart";
    ensure_dir(user_dir);
    std::string user_file = user_dir + "/" + filename;
    std::string sys_file = "/etc/xdg/autostart/" + filename;

    std::error_code ec;
    if (!fs::exists(user_file, ec)) {
        if (fs::exists(sys_file, ec)) {
            fs::copy_file(sys_file, user_file, ec);
        } else {
            return { -1, "Startup entry not found: " + filename };
        }
    }

    std::ifstream ifs(user_file);
    if (!ifs.is_open()) return { -1, "Cannot open " + user_file };
    std::vector<std::string> lines;
    std::string line;
    bool has_gnome = false, has_hidden = false;
    while (std::getline(ifs, line)) {
        if (line.rfind("X-GNOME-Autostart-enabled=", 0) == 0) {
            lines.push_back(std::string("X-GNOME-Autostart-enabled=") + (enable ? "true" : "false"));
            has_gnome = true;
        } else if (line.rfind("Hidden=", 0) == 0) {
            lines.push_back(std::string("Hidden=") + (enable ? "false" : "true"));
            has_hidden = true;
        } else {
            lines.push_back(line);
        }
    }
    if (!has_gnome) lines.push_back(std::string("X-GNOME-Autostart-enabled=") + (enable ? "true" : "false"));
    if (!has_hidden) lines.push_back(std::string("Hidden=") + (enable ? "false" : "true"));

    std::ofstream ofs(user_file, std::ios::trunc);
    for (const auto& l : lines) ofs << l << "\n";
    return { 0, std::string(enable ? "Enabled " : "Disabled ") + filename };
}

std::vector<StorageTarget> audit_storage_targets() {
    std::vector<StorageTarget> out;

    StorageTarget cache;
    cache.id = "user-cache";
    cache.label = "User Application Cache";
    cache.path = home_dir() + "/.cache";
    cache.size_kb = dir_size_kb(cache.path);
    cache.requires_root = false;
    cache.description = "Temporary thumbnail, browser, and app caches in ~/.cache";
    out.push_back(std::move(cache));

    StorageTarget trash;
    trash.id = "user-trash";
    trash.label = "Desktop Trash";
    trash.path = home_dir() + "/.local/share/Trash/files";
    trash.size_kb = dir_size_kb(trash.path);
    trash.requires_root = false;
    trash.description = "Deleted files sitting in Trash";
    out.push_back(std::move(trash));

    StorageTarget apt_cache;
    apt_cache.id = "apt-cache";
    apt_cache.label = "APT Downloaded Package Cache";
    apt_cache.path = "/var/cache/apt/archives";
    apt_cache.size_kb = dir_size_kb(apt_cache.path);
    apt_cache.requires_root = true;
    apt_cache.description = "Cached .deb archives from previous apt installs";
    out.push_back(std::move(apt_cache));

    StorageTarget journals;
    journals.id = "systemd-journal";
    journals.label = "Systemd Journal Logs";
    journals.path = "/var/log/journal";
    journals.size_kb = dir_size_kb(journals.path);
    journals.requires_root = true;
    journals.description = "Historical system journal logs (vacuum to 100MB)";
    out.push_back(std::move(journals));

    return out;
}

CommandResult clean_storage_target(const std::string& id, bool gui_pkexec) {
    std::error_code ec;
    if (id == "user-trash") {
        std::string p = home_dir() + "/.local/share/Trash/files";
        if (fs::exists(p, ec)) {
            for (const auto& entry : fs::directory_iterator(p, ec)) {
                fs::remove_all(entry.path(), ec);
            }
        }
        return { 0, "Emptied user Trash." };
    }
    if (id == "user-cache") {
        std::string p = home_dir() + "/.cache/thumbnails";
        if (fs::exists(p, ec)) fs::remove_all(p, ec);
        return { 0, "Cleared thumbnail cache (~/.cache/thumbnails)." };
    }
    if (id == "apt-cache") {
        return run_privileged({"apt-get", "clean"}, gui_pkexec);
    }
    if (id == "systemd-journal") {
        return run_privileged({"journalctl", "--vacuum-size=100M"}, gui_pkexec);
    }
    return { -1, "Unknown storage target: " + id };
}

} // namespace syspulse
