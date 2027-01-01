#include "syspulse/common.hpp"
#include "syspulse/db.hpp"
#include "syspulse/metrics.hpp"
#include "syspulse/packages.hpp"
#include "syspulse/services.hpp"
#include "syspulse/system_extras.hpp"

#include <gtk/gtk.h>
#include <libayatana-appindicator/app-indicator.h>
#include <webkit2/webkit2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::string gui_socket_path() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    std::string base = (rt && *rt) ? std::string(rt) : "/tmp";
    return base + "/syspulse-bar-" + std::to_string(getuid()) + ".sock";
}

bool notify_existing_instance(int tab_index) {
    std::string path = gui_socket_path();
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        close(fd);
        return false;
    }
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    std::string msg = "OPEN:" + std::to_string(tab_index) + "\n";
    ssize_t written = write(fd, msg.data(), msg.size());
    (void)written;
    close(fd);
    return true;
}

// Lightweight JSON field extractor for flat bridge payloads
std::string extract_json_str(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\":\"";
    auto pos = json.find(pat);
    if (pos == std::string::npos) return "";
    pos += pat.size();
    std::string out;
    for (size_t i = pos; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            char next = json[++i];
            if (next == 'n') out.push_back('\n');
            else if (next == 't') out.push_back('\t');
            else out.push_back(next);
        } else if (json[i] == '"') {
            break;
        } else {
            out.push_back(json[i]);
        }
    }
    return out;
}

struct AppState {
    std::unique_ptr<syspulse::Database> db;
    syspulse::CpuSnapshot prev_cpu{};
    syspulse::SystemMetrics latest_metrics{};
    syspulse::SoftwareAudit latest_audit{};
    std::vector<syspulse::ServiceInfo> latest_services{};
    std::vector<syspulse::CronJobEntry> latest_cron{};
    std::vector<syspulse::StartupAppEntry> latest_startup{};
    std::vector<syspulse::StorageTarget> latest_storage{};
    std::mutex data_mutex;

    int ipc_fd = -1;
    int pending_tab = 0;

    AppIndicator* indicator = nullptr;
    GtkWidget* menu_status_item = nullptr;
    GtkWidget* menu_ram_item = nullptr;
    GtkWidget* menu_cpu_item = nullptr;
    GtkWidget* menu_swap_item = nullptr;
    GtkWidget* menu_disk_item = nullptr;
    GtkWidget* menu_overlap_item = nullptr;
    std::array<GtkWidget*, 3> menu_top_items{};

    GtkWidget* window = nullptr;
    GtkWidget* webview = nullptr;

    std::atomic<bool> task_busy{false};
    int unused_days = 14;
    bool no_auto_rescan = true;
    int64_t last_overlap_notify_ts = 0;
    int tick_counter = 0;
};

AppState* g_app = nullptr;

std::string format_uptime(double sec) {
    long total = static_cast<long>(sec);
    long days = total / 86400;
    long hrs = (total % 86400) / 3600;
    long mins = (total % 3600) / 60;
    std::ostringstream oss;
    if (days > 0) oss << days << "d ";
    oss << hrs << "h " << mins << "m";
    return oss.str();
}

std::string format_ts(int64_t epoch) {
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_buf);
    return std::string(buf);
}

std::string make_bar_meter(double pct, int width = 10) {
    double clamped = std::clamp(pct, 0.0, 100.0);
    int filled = static_cast<int>((clamped / 100.0) * width + 0.5);
    std::string bar = "[";
    for (int i = 0; i < width; ++i) {
        bar += (i < filled) ? "█" : "░";
    }
    bar += "]";
    return bar;
}

std::string fit_col(const std::string& s, size_t width) {
    if (s.size() > width) return s.substr(0, width - 1) + ".";
    return s + std::string(width - s.size(), ' ');
}

std::string format_gb_short(uint64_t kb) {
    double gb = static_cast<double>(kb) / (1024.0 * 1024.0);
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << gb << "G";
    return oss.str();
}

std::string format_mb_int(uint64_t kb) {
    uint64_t mb = kb / 1024ULL;
    std::ostringstream oss;
    oss << std::setw(4) << mb << " MB";
    return oss.str();
}

void eval_js(const std::string& script) {
    if (!g_app || !g_app->webview) return;
    webkit_web_view_evaluate_javascript(
        WEBKIT_WEB_VIEW(g_app->webview),
        script.c_str(),
        static_cast<gssize>(script.size()),
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr);
}

void push_metrics_to_ui(const syspulse::SystemMetrics& m) {
    double swap_pct = (m.swap_total_kb > 0)
        ? (static_cast<double>(m.swap_used_kb) * 100.0 / static_cast<double>(m.swap_total_kb))
        : 0.0;
    auto history = g_app->db->recent_telemetry(12);

    std::ostringstream js;
    js << std::fixed << std::setprecision(1);
    js << "if(window.syspulseUpdateMetrics) window.syspulseUpdateMetrics({"
       << "\"hostname\":\"" << syspulse::json_escape(m.hostname) << "\","
       << "\"os_name\":\"" << syspulse::json_escape(m.os_name) << "\","
       << "\"kernel\":\"" << syspulse::json_escape(m.kernel_version) << "\","
       << "\"arch\":\"" << syspulse::json_escape(m.arch) << "\","
       << "\"disk_used\":\"" << syspulse::json_escape(syspulse::format_kb(m.disk_used_kb)) << "\","
       << "\"disk_total\":\"" << syspulse::json_escape(syspulse::format_kb(m.disk_total_kb)) << "\","
       << "\"disk_free\":\"" << syspulse::json_escape(syspulse::format_kb(m.disk_free_kb)) << "\","
       << "\"uptime\":\"" << syspulse::json_escape(format_uptime(m.uptime_sec)) << "\","
       << "\"ram_used\":\"" << syspulse::json_escape(syspulse::format_kb(m.ram_used_kb)) << "\","
       << "\"ram_total\":\"" << syspulse::json_escape(syspulse::format_kb(m.ram_total_kb)) << "\","
       << "\"ram_pct\":" << m.ram_used_pct << ","
       << "\"swap_used\":\"" << syspulse::json_escape(syspulse::format_kb(m.swap_used_kb)) << "\","
       << "\"swap_total\":\"" << syspulse::json_escape(syspulse::format_kb(m.swap_total_kb)) << "\","
       << "\"swap_pct\":" << swap_pct << ","
       << "\"cpu_pct\":" << m.cpu_pct << ","
       << "\"load_1m\":" << m.load_1m << ","
       << "\"load_5m\":" << m.load_5m << ","
       << "\"load_15m\":" << m.load_15m << ","
       << "\"cores\":" << m.cpu_cores << ","
       << "\"process_count\":" << m.process_count << ","
       << "\"overlap_score\":" << m.overlap_score << ","
       << "\"is_overlapping\":" << (m.is_overlapping ? "true" : "false") << ","
       << "\"reasons\":[";
    for (size_t i = 0; i < m.overlap_reasons.size(); ++i) {
        if (i > 0) js << ",";
        js << "\"" << syspulse::json_escape(m.overlap_reasons[i]) << "\"";
    }
    js << "],\"top_processes\":[";
    for (size_t i = 0; i < m.top_processes.size(); ++i) {
        const auto& p = m.top_processes[i];
        if (i > 0) js << ",";
        js << "{\"pid\":" << p.pid
           << ",\"name\":\"" << syspulse::json_escape(p.name) << "\""
           << ",\"rss\":\"" << syspulse::json_escape(syspulse::format_kb(p.rss_kb)) << "\""
           << ",\"cmdline\":\"" << syspulse::json_escape(p.cmdline) << "\"}";
    }
    js << "],\"history\":[";
    for (size_t i = 0; i < history.size(); ++i) {
        const auto& h = history[i];
        if (i > 0) js << ",";
        js << "{\"ts\":\"" << syspulse::json_escape(format_ts(h.ts)) << "\""
           << ",\"cpu\":" << h.cpu_pct
           << ",\"ram\":\"" << syspulse::json_escape(syspulse::format_kb(h.ram_used_kb)) << "\""
           << ",\"swap\":\"" << syspulse::json_escape(syspulse::format_kb(h.swap_used_kb)) << "\""
           << ",\"overlap\":" << h.overlap_score
           << ",\"summary\":\"" << syspulse::json_escape(h.alert_summary) << "\"}";
    }
    js << "]});";
    eval_js(js.str());
}

void push_audit_to_ui() {
    std::lock_guard<std::mutex> lk(g_app->data_mutex);
    int64_t now = syspulse::now_epoch();
    int heavy = 0;
    for (const auto& s : g_app->latest_services) {
        if (s.category == "heavy-dev" || s.category == "optional-bg") heavy++;
    }

    std::ostringstream js;
    js << "if(window.syspulseUpdateAudit) window.syspulseUpdateAudit({"
       << "\"apt_count\":" << g_app->latest_audit.apt_count << ","
       << "\"snap_count\":" << g_app->latest_audit.snap_count << ","
       << "\"flatpak_count\":" << g_app->latest_audit.flatpak_count << ","
       << "\"local_count\":" << g_app->latest_audit.local_bin_count << ","
       << "\"dup_groups\":" << g_app->latest_audit.duplicates.size() << ","
       << "\"unused_count\":" << g_app->latest_audit.unused_packages.size() << ","
       << "\"reclaimable\":\"" << syspulse::json_escape(syspulse::format_kb(g_app->latest_audit.reclaimable_unused_kb)) << "\","
       << "\"heavy_services\":" << heavy << ","
       << "\"packages\":[";
    for (size_t i = 0; i < g_app->latest_audit.packages.size(); ++i) {
        const auto& p = g_app->latest_audit.packages[i];
        if (i > 0) js << ",";
        js << "{\"name\":\"" << syspulse::json_escape(p.name) << "\""
           << ",\"source\":\"" << syspulse::json_escape(p.source) << "\""
           << ",\"version\":\"" << syspulse::json_escape(p.version) << "\""
           << ",\"size\":\"" << syspulse::json_escape(syspulse::format_kb(p.size_kb)) << "\""
           << ",\"status\":\"" << syspulse::json_escape(p.usage_status) << "\""
           << ",\"last_used\":\"" << syspulse::json_escape(syspulse::format_age_days(p.last_used_ts, now)) << "\""
           << ",\"is_unused\":" << (p.is_unused ? "true" : "false")
           << ",\"is_duplicate\":" << (p.is_duplicate ? "true" : "false")
           << ",\"dup_group\":\"" << syspulse::json_escape(p.duplicate_group) << "\""
           << ",\"summary\":\"" << syspulse::json_escape(p.summary) << "\"}";
    }
    js << "],\"services\":[";
    for (size_t i = 0; i < g_app->latest_services.size(); ++i) {
        const auto& s = g_app->latest_services[i];
        if (i > 0) js << ",";
        js << "{\"unit\":\"" << syspulse::json_escape(s.unit) << "\""
           << ",\"scope\":\"" << syspulse::json_escape(s.scope) << "\""
           << ",\"category\":\"" << syspulse::json_escape(s.category) << "\""
           << ",\"ram\":\"" << syspulse::json_escape(syspulse::format_kb(s.memory_kb)) << "\""
           << ",\"boot_state\":\"" << syspulse::json_escape(s.unit_file_state) << "\""
           << ",\"description\":\"" << syspulse::json_escape(s.description) << "\"}";
    }
    js << "]});";
    eval_js(js.str());
}

void push_toast_to_ui(const std::string& title, const std::string& msg, const std::string& variant) {
    std::string js = "if(window.syspulseActionResult) window.syspulseActionResult({"
                     "\"title\":\"" + syspulse::json_escape(title) + "\","
                     "\"message\":\"" + syspulse::json_escape(msg) + "\","
                     "\"variant\":\"" + syspulse::json_escape(variant) + "\"});";
    eval_js(js);
}

void push_logs_to_ui(const std::string& source) {
    std::string path = (source == "daemon") ? syspulse::daemon_log_path() : syspulse::action_log_path();
    std::string content = syspulse::read_log_tail(path, 250);
    std::error_code ec;
    uint64_t fsz = std::filesystem::exists(path, ec)
        ? static_cast<uint64_t>(std::filesystem::file_size(path, ec))
        : 0;
    std::string js = "if(window.syspulseUpdateLogs) window.syspulseUpdateLogs({"
                     "\"path\":\"" + syspulse::json_escape(path) + "\","
                     "\"dir\":\"" + syspulse::json_escape(syspulse::log_dir()) + "\","
                     "\"size\":\"" + syspulse::json_escape(syspulse::format_bytes(fsz)) + "\","
                     "\"content\":\"" + syspulse::json_escape(content) + "\"});";
    eval_js(js);
}

void push_notifications_to_ui() {
    auto list = g_app->db->list_notifications(60);
    int unread = g_app->db->unread_notification_count();
    std::ostringstream js;
    js << "if(window.syspulseUpdateNotifications) window.syspulseUpdateNotifications({"
       << "\"unread\":" << unread << ",\"items\":[";
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& n = list[i];
        if (i > 0) js << ",";
        js << "{\"id\":" << n.id
           << ",\"ts\":\"" << syspulse::json_escape(format_ts(n.ts)) << "\""
           << ",\"level\":\"" << syspulse::json_escape(n.level) << "\""
           << ",\"category\":\"" << syspulse::json_escape(n.category) << "\""
           << ",\"title\":\"" << syspulse::json_escape(n.title) << "\""
           << ",\"message\":\"" << syspulse::json_escape(n.message) << "\""
           << ",\"read\":" << (n.read ? "true" : "false") << "}";
    }
    js << "]});";
    eval_js(js.str());
}

void push_extras_to_ui() {
    std::lock_guard<std::mutex> lk(g_app->data_mutex);
    std::ostringstream js;
    js << "if(window.syspulseUpdateExtras) window.syspulseUpdateExtras({\"cron\":[";
    for (size_t i = 0; i < g_app->latest_cron.size(); ++i) {
        const auto& c = g_app->latest_cron[i];
        if (i > 0) js << ",";
        js << "{\"id\":" << c.id
           << ",\"scope\":\"" << syspulse::json_escape(c.scope) << "\""
           << ",\"schedule\":\"" << syspulse::json_escape(c.schedule) << "\""
           << ",\"command\":\"" << syspulse::json_escape(c.command) << "\""
           << ",\"source\":\"" << syspulse::json_escape(c.source) << "\""
           << ",\"enabled\":" << (c.enabled ? "true" : "false") << "}";
    }
    js << "],\"startup\":[";
    for (size_t i = 0; i < g_app->latest_startup.size(); ++i) {
        const auto& s = g_app->latest_startup[i];
        if (i > 0) js << ",";
        js << "{\"filename\":\"" << syspulse::json_escape(s.filename) << "\""
           << ",\"name\":\"" << syspulse::json_escape(s.name) << "\""
           << ",\"exec\":\"" << syspulse::json_escape(s.exec_cmd) << "\""
           << ",\"comment\":\"" << syspulse::json_escape(s.comment) << "\""
           << ",\"scope\":\"" << syspulse::json_escape(s.scope) << "\""
           << ",\"enabled\":" << (s.enabled ? "true" : "false") << "}";
    }
    js << "],\"storage\":[";
    for (size_t i = 0; i < g_app->latest_storage.size(); ++i) {
        const auto& st = g_app->latest_storage[i];
        if (i > 0) js << ",";
        js << "{\"id\":\"" << syspulse::json_escape(st.id) << "\""
           << ",\"label\":\"" << syspulse::json_escape(st.label) << "\""
           << ",\"path\":\"" << syspulse::json_escape(st.path) << "\""
           << ",\"size\":\"" << syspulse::json_escape(syspulse::format_kb(st.size_kb)) << "\""
           << ",\"requires_root\":" << (st.requires_root ? "true" : "false")
           << ",\"description\":\"" << syspulse::json_escape(st.description) << "\"}";
    }
    js << "]});";
    eval_js(js.str());
}

void refresh_extras_async() {
    std::thread([]() {
        auto crons = syspulse::list_cron_jobs();
        auto startups = syspulse::list_startup_apps();
        auto storage = syspulse::audit_storage_targets();
        {
            std::lock_guard<std::mutex> lk(g_app->data_mutex);
            g_app->latest_cron = std::move(crons);
            g_app->latest_startup = std::move(startups);
            g_app->latest_storage = std::move(storage);
        }
        g_idle_add([](gpointer) -> gboolean {
            push_extras_to_ui();
            return G_SOURCE_REMOVE;
        }, nullptr);
    }).detach();
}

void send_desktop_notification(const std::string& level, const std::string& title, const std::string& message) {
    if (!syspulse::command_exists("notify-send")) return;
    std::string urgency = (level == "danger") ? "critical" : ((level == "warning") ? "normal" : "low");
    std::string icon = syspulse::app_icon_path();
    std::thread([urgency, icon, title, message]() {
        std::vector<std::string> args = {
            "notify-send", "-a", "SysPulse", "-u", urgency
        };
        if (!icon.empty()) {
            args.push_back("-i");
            args.push_back(icon);
        }
        args.push_back(title);
        args.push_back(message);
        syspulse::run_argv(args);
    }).detach();
}

void add_and_notify(const std::string& level,
                    const std::string& category,
                    const std::string& title,
                    const std::string& message) {
    g_app->db->add_notification(level, category, title, message);
    std::string log_lvl = (level == "danger") ? "ERROR" : ((level == "warning") ? "WARN" : ((level == "success") ? "OK" : "INFO"));
    syspulse::append_structured_log(syspulse::action_log_path(), log_lvl, category, "syspulse-bar", title + ": " + message);
    push_notifications_to_ui();
    push_toast_to_ui(title, message, level);
    send_desktop_notification(level, title, message);
}

void push_settings_to_ui() {
    auto get_bool = [](const std::string& k, bool def) {
        auto v = g_app->db->get_pref(k);
        if (!v.has_value()) {
            g_app->db->set_pref(k, def ? "1" : "0");
            return def;
        }
        return *v == "1" || *v == "true";
    };
    auto get_str = [](const std::string& k, const std::string& def) {
        auto v = g_app->db->get_pref(k);
        if (!v.has_value()) {
            g_app->db->set_pref(k, def);
            return def;
        }
        return *v;
    };

    bool no_auto_update = get_bool("no_auto_update", true);
    bool no_auto_pull = get_bool("no_auto_pull", true);
    bool no_auto_rescan = get_bool("no_auto_rescan", true);
    std::string unused_days = get_str("unused_days", "14");
    std::string refresh_sec = get_str("refresh_sec", "2");

    g_app->no_auto_rescan = no_auto_rescan;
    g_app->unused_days = std::max(1, std::atoi(unused_days.c_str()));

    // Check system auto-update timers & crash popup state
    auto r_apt = syspulse::run_shell("systemctl is-enabled apt-daily.timer apt-daily-upgrade.timer 2>/dev/null | tr '\\n' ' '");
    std::string apt_timer_state = syspulse::trim(r_apt.output);
    if (apt_timer_state.empty()) apt_timer_state = "unknown";

    auto r_crash_svc = syspulse::run_shell("systemctl --user is-enabled update-notifier-crash.service 2>/dev/null || true");
    std::string crash_svc_state = syspulse::trim(r_crash_svc.output);
    if (crash_svc_state.empty()) crash_svc_state = "enabled";

    std::string apport_state = "enabled";
    {
        std::ifstream ifs("/etc/default/apport");
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.find("enabled=0") != std::string::npos) apport_state = "disabled";
        }
    }

    std::ostringstream js;
    js << "if(window.syspulseUpdateSettings) window.syspulseUpdateSettings({"
       << "\"no_auto_update\":" << (no_auto_update ? "true" : "false") << ","
       << "\"no_auto_pull\":" << (no_auto_pull ? "true" : "false") << ","
       << "\"no_auto_rescan\":" << (no_auto_rescan ? "true" : "false") << ","
       << "\"unused_days\":\"" << syspulse::json_escape(unused_days) << "\","
       << "\"refresh_sec\":\"" << syspulse::json_escape(refresh_sec) << "\","
       << "\"apt_timer_state\":\"" << syspulse::json_escape(apt_timer_state) << "\","
       << "\"crash_popup_state\":\"" << syspulse::json_escape(crash_svc_state + " / apport:" + apport_state) << "\""
       << "});";
    eval_js(js.str());
}

void scan_system_crash_reports() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists("/var/crash", ec)) return;
    std::string seen = g_app->db->get_pref("seen_crash_files").value_or("");
    bool changed = false;

    for (const auto& entry : fs::directory_iterator("/var/crash", ec)) {
        std::string fn = entry.path().filename().string();
        if (fn.size() < 6 || fn.rfind(".crash") != fn.size() - 6) continue;
        if (seen.find(fn) != std::string::npos) continue;

        seen += fn + ";";
        changed = true;
        add_and_notify(
            "warning",
            "CRASH",
            "System Crash Report Detected",
            "Crash dump recorded in /var/crash/" + fn + ". Saved to System Notifications.");
    }
    if (changed) {
        g_app->db->set_pref("seen_crash_files", seen);
    }
}

void trigger_background_audit() {
    if (g_app->task_busy.exchange(true)) return;
    int days = g_app->unused_days;
    std::thread([days]() {
        auto usage = g_app->db->load_app_usage();
        auto audit = syspulse::audit_installed_software(usage, days);
        auto svcs = syspulse::list_running_services();
        auto crons = syspulse::list_cron_jobs();
        auto startups = syspulse::list_startup_apps();
        auto storage = syspulse::audit_storage_targets();
        int heavy = 0;
        for (const auto& s : svcs) {
            if (s.category == "heavy-dev" || s.category == "optional-bg") heavy++;
        }
        std::ostringstream logmsg;
        logmsg << "Audit complete: " << audit.packages.size() << " packages "
               << "(APT:" << audit.apt_count << ", Snap:" << audit.snap_count
               << ", Flatpak:" << audit.flatpak_count << ", Local:" << audit.local_bin_count << "), "
               << audit.duplicates.size() << " duplicate groups, "
               << audit.unused_packages.size() << " unused ("
               << syspulse::format_kb(audit.reclaimable_unused_kb) << " reclaimable), "
               << heavy << " heavy/optional background services";
        syspulse::append_structured_log(syspulse::action_log_path(), "OK", "AUDIT", "syspulse-bar", logmsg.str());

        {
            std::lock_guard<std::mutex> lk(g_app->data_mutex);
            g_app->latest_audit = std::move(audit);
            g_app->latest_services = std::move(svcs);
            g_app->latest_cron = std::move(crons);
            g_app->latest_startup = std::move(startups);
            g_app->latest_storage = std::move(storage);
        }
        g_idle_add([](gpointer) -> gboolean {
            push_audit_to_ui();
            push_extras_to_ui();
            g_app->task_busy.store(false);
            return G_SOURCE_REMOVE;
        }, nullptr);
    }).detach();
}

void run_async_command(const std::string& label, const std::string& category, std::function<syspulse::CommandResult()> fn) {
    if (g_app->task_busy.exchange(true)) {
        push_toast_to_ui("Task Busy", "Another operation is already running.", "warning");
        return;
    }
    syspulse::append_structured_log(syspulse::action_log_path(), "INFO", category, "syspulse-bar", "Started: " + label);
    std::thread([label, category, fn]() {
        auto res = fn();
        struct DonePayload {
            std::string label;
            std::string category;
            syspulse::CommandResult res;
        };
        auto* payload = new DonePayload{label, category, std::move(res)};
        g_idle_add([](gpointer data) -> gboolean {
            auto* p = static_cast<DonePayload*>(data);
            bool ok = (p->res.exit_code == 0);
            std::string detail = syspulse::trim(p->res.output);
            if (detail.size() > 260) detail = detail.substr(0, 257) + "...";
            syspulse::append_structured_log(
                syspulse::action_log_path(),
                ok ? "OK" : "ERROR",
                p->category,
                "syspulse-bar",
                p->label + " (exit=" + std::to_string(p->res.exit_code) + ")" + (detail.empty() ? "" : " | " + detail));

            std::string summary = ok
                ? (p->label + " completed successfully.")
                : (p->res.exit_code == 126
                    ? (p->label + " cancelled (authorization declined).")
                    : (p->label + " failed (exit " + std::to_string(p->res.exit_code) + "). Check Activity Logs."));
            std::string n_lvl = ok ? "success" : (p->res.exit_code == 126 ? "warning" : "danger");
            std::string n_ttl = ok ? "Completed" : (p->res.exit_code == 126 ? "Authorization Cancelled" : "Action Failed");
            g_app->db->add_notification(n_lvl, p->category, n_ttl, summary);
            push_notifications_to_ui();
            push_settings_to_ui();
            push_toast_to_ui(n_ttl, summary, n_lvl);
            g_app->task_busy.store(false);
            trigger_background_audit();
            delete p;
            return G_SOURCE_REMOVE;
        }, payload);
    }).detach();
}

gboolean on_metrics_tick(gpointer) {
    bool win_visible = (g_app->window && gtk_widget_get_visible(g_app->window));
    bool do_full_scan = win_visible || (g_app->tick_counter % 5 == 0); // full /proc scan only when open or every 10s
    g_app->tick_counter++;

    auto m = do_full_scan
        ? syspulse::collect_metrics(&g_app->prev_cpu, 15)
        : syspulse::collect_fast_metrics(&g_app->prev_cpu);
    {
        std::lock_guard<std::mutex> lk(g_app->data_mutex);
        if (do_full_scan) {
            g_app->latest_metrics = m;
        } else {
            g_app->latest_metrics.ram_total_kb = m.ram_total_kb;
            g_app->latest_metrics.ram_used_kb = m.ram_used_kb;
            g_app->latest_metrics.ram_used_pct = m.ram_used_pct;
            g_app->latest_metrics.cpu_pct = m.cpu_pct;
            g_app->latest_metrics.swap_used_kb = m.swap_used_kb;
            g_app->latest_metrics.load_1m = m.load_1m;
        }
    }

    std::ostringstream bar_lbl;
    bar_lbl << std::fixed << std::setprecision(1);
    double ram_used_gb = static_cast<double>(m.ram_used_kb) / (1024.0 * 1024.0);
    double ram_tot_gb = static_cast<double>(m.ram_total_kb) / (1024.0 * 1024.0);
    bar_lbl << "RAM " << std::setw(4) << ram_used_gb << "/" << ram_tot_gb << "G ("
            << std::setw(2) << static_cast<int>(m.ram_used_pct) << "%) | CPU "
            << std::setw(2) << static_cast<int>(m.cpu_pct) << "%";

    app_indicator_set_label(g_app->indicator, bar_lbl.str().c_str(), "RAM 99.9/99.9G (99%) | CPU 99%");

    if (g_app->menu_ram_item) {
        std::ostringstream rs;
        rs << "RAM   " << make_bar_meter(m.ram_used_pct, 10) << " "
           << std::setw(3) << static_cast<int>(m.ram_used_pct) << "% ("
           << format_gb_short(m.ram_used_kb) << "/" << format_gb_short(m.ram_total_kb) << ")";
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_ram_item), rs.str().c_str());
    }
    if (g_app->menu_cpu_item) {
        std::ostringstream cs;
        cs << std::fixed << std::setprecision(1)
           << "CPU   " << make_bar_meter(m.cpu_pct, 10) << " "
           << std::setw(3) << static_cast<int>(m.cpu_pct) << "% (Load " << m.load_1m << ")";
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_cpu_item), cs.str().c_str());
    }
    if (g_app->menu_swap_item) {
        double sw_pct = m.swap_total_kb > 0
            ? (static_cast<double>(m.swap_used_kb) * 100.0 / static_cast<double>(m.swap_total_kb))
            : 0.0;
        std::ostringstream sw;
        sw << "Swap  " << make_bar_meter(sw_pct, 10) << " "
           << std::setw(3) << static_cast<int>(sw_pct) << "% ("
           << format_gb_short(m.swap_used_kb) << "/" << format_gb_short(m.swap_total_kb) << ")";
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_swap_item), sw.str().c_str());
    }
    if (g_app->menu_disk_item) {
        double dk_pct = m.disk_total_kb > 0
            ? (static_cast<double>(m.disk_used_kb) * 100.0 / static_cast<double>(m.disk_total_kb))
            : 0.0;
        std::ostringstream dk;
        dk << "Disk  " << make_bar_meter(dk_pct, 10) << " "
           << std::setw(3) << static_cast<int>(dk_pct) << "% ("
           << format_gb_short(m.disk_used_kb) << "/" << format_gb_short(m.disk_total_kb) << ")";
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_disk_item), dk.str().c_str());
    }
    if (do_full_scan) {
        scan_system_crash_reports();

        if (g_app->menu_overlap_item) {
            std::ostringstream os;
            os << "Ovrlp " << make_bar_meter(static_cast<double>(m.overlap_score), 10) << " "
               << std::setw(3) << m.overlap_score << "% "
               << (m.is_overlapping ? "(Alert)" : "(OK)   ");
            gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_overlap_item), os.str().c_str());
        }

        for (size_t i = 0; i < g_app->menu_top_items.size(); ++i) {
            if (!g_app->menu_top_items[i]) continue;
            if (i < m.top_processes.size()) {
                const auto& p = m.top_processes[i];
                std::string line = std::to_string(i + 1) + ". " + fit_col(p.name, 14) + "  " + format_mb_int(p.rss_kb);
                gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_top_items[i]), line.c_str());
                gtk_widget_show(g_app->menu_top_items[i]);
            } else {
                gtk_widget_hide(g_app->menu_top_items[i]);
            }
        }
    }

    if (win_visible) {
        push_metrics_to_ui(m);
    }

    int64_t now = syspulse::now_epoch();
    if (do_full_scan && m.is_overlapping && (now - g_app->last_overlap_notify_ts >= 300)) {
        g_app->last_overlap_notify_ts = now;
        std::string msg = "Overlap score " + std::to_string(m.overlap_score) + "/100: " + syspulse::join(m.overlap_reasons, "; ");
        g_app->db->add_notification("warning", "OVERLAP", "System Contention Detected", msg);
        if (g_app->window && gtk_widget_get_visible(g_app->window)) {
            push_notifications_to_ui();
        }
    }

    return G_SOURCE_CONTINUE;
}

void on_js_message(WebKitUserContentManager*, WebKitJavascriptResult* js_result, gpointer) {
    JSCValue* val = webkit_javascript_result_get_js_value(js_result);
    if (!val || !jsc_value_is_string(val)) return;
    gchar* raw = jsc_value_to_string(val);
    if (!raw) return;
    std::string json(raw);
    g_free(raw);

    std::string action = extract_json_str(json, "action");
    if (action == "ready") {
        {
            std::lock_guard<std::mutex> lk(g_app->data_mutex);
            push_metrics_to_ui(g_app->latest_metrics);
        }
        push_audit_to_ui();
        push_extras_to_ui();
        push_logs_to_ui("actions");
        push_settings_to_ui();
        scan_system_crash_reports();
        push_notifications_to_ui();
        if (g_app->pending_tab > 0) {
            eval_js("if(window.syspulseSwitchTab) window.syspulseSwitchTab(" + std::to_string(g_app->pending_tab) + ");");
            g_app->pending_tab = 0;
        }
        return;
    }
    if (action == "refresh_extras") {
        refresh_extras_async();
        return;
    }
    if (action == "add_cron") {
        std::string sched = extract_json_str(json, "schedule");
        std::string cmd = extract_json_str(json, "command");
        run_async_command("Add Cron Job (" + sched + ")", "CRON", [sched, cmd]() {
            return syspulse::add_user_cron_job(sched, cmd);
        });
        return;
    }
    if (action == "toggle_cron") {
        int id = std::atoi(extract_json_str(json, "id").c_str());
        run_async_command("Toggle Cron Job #" + std::to_string(id), "CRON", [id]() {
            return syspulse::toggle_user_cron_job(id);
        });
        return;
    }
    if (action == "delete_cron") {
        int id = std::atoi(extract_json_str(json, "id").c_str());
        run_async_command("Delete Cron Job #" + std::to_string(id), "CRON", [id]() {
            return syspulse::delete_user_cron_job(id);
        });
        return;
    }
    if (action == "toggle_startup") {
        std::string fn = extract_json_str(json, "filename");
        bool en = (extract_json_str(json, "enable") == "1");
        run_async_command(std::string(en ? "Enable" : "Disable") + " Startup App " + fn, "STARTUP", [fn, en]() {
            return syspulse::toggle_startup_app(fn, en);
        });
        return;
    }
    if (action == "clean_storage") {
        std::string id = extract_json_str(json, "id");
        run_async_command("Clean Storage: " + id, "STORAGE", [id]() {
            return syspulse::clean_storage_target(id, true);
        });
        return;
    }
    if (action == "mark_notifications_read") {
        g_app->db->mark_notifications_read();
        push_notifications_to_ui();
        return;
    }
    if (action == "clear_notifications") {
        g_app->db->clear_notifications();
        push_notifications_to_ui();
        push_toast_to_ui("Notifications Cleared", "All stored system notifications removed.", "info");
        return;
    }
    if (action == "copy_text") {
        std::string text = extract_json_str(json, "text");
        std::string label = extract_json_str(json, "label");
        if (GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD)) {
            gtk_clipboard_set_text(cb, text.c_str(), static_cast<gint>(text.size()));
            gtk_clipboard_store(cb);
        }
        if (GtkClipboard* prim = gtk_clipboard_get(GDK_SELECTION_PRIMARY)) {
            gtk_clipboard_set_text(prim, text.c_str(), static_cast<gint>(text.size()));
        }
        push_toast_to_ui("Copied", label.empty() ? "Copied to clipboard." : label, "success");
        return;
    }
    if (action == "save_settings") {
        g_app->db->set_pref("no_auto_update", extract_json_str(json, "no_auto_update") == "1" ? "1" : "0");
        g_app->db->set_pref("no_auto_pull", extract_json_str(json, "no_auto_pull") == "1" ? "1" : "0");
        g_app->db->set_pref("no_auto_rescan", extract_json_str(json, "no_auto_rescan") == "1" ? "1" : "0");
        std::string udays = extract_json_str(json, "unused_days");
        if (!udays.empty()) g_app->db->set_pref("unused_days", udays);
        syspulse::append_structured_log(syspulse::action_log_path(), "OK", "SETTINGS", "syspulse-bar",
            "Saved settings: no_auto_update=" + g_app->db->get_pref("no_auto_update").value_or("1") +
            ", no_auto_pull=" + g_app->db->get_pref("no_auto_pull").value_or("1") +
            ", no_auto_rescan=" + g_app->db->get_pref("no_auto_rescan").value_or("1"));
        push_settings_to_ui();
        push_toast_to_ui("Settings Saved", "Manual-only update & sync policy saved.", "success");
        return;
    }
    if (action == "disable_system_auto_updates") {
        run_async_command("Disable System Auto-Update Timers", "SETTINGS", []() {
            return syspulse::run_privileged(
                {"systemctl", "disable", "--now", "apt-daily.timer", "apt-daily-upgrade.timer"},
                true);
        });
        return;
    }
    if (action == "suppress_crash_popups") {
        run_async_command("Route Crash Popups to SysPulse Notifications", "SETTINGS", []() {
            auto r0 = syspulse::run_argv({"gsettings", "set", "com.ubuntu.update-notifier", "show-apport-crashes", "false"});
            auto r1 = syspulse::run_argv({"systemctl", "--user", "mask", "--now", "update-notifier-crash.service"});
            syspulse::CommandResult out;
            out.exit_code = (r0.exit_code == 0 || r1.exit_code == 0) ? 0 : 1;
            out.output = r0.output + "\n" + r1.output;
            return out;
        });
        return;
    }
    if (action == "rescan") {
        syspulse::append_structured_log(syspulse::action_log_path(), "INFO", "AUDIT", "syspulse-bar", "Manual system & software rescan triggered");
        trigger_background_audit();
        return;
    }
    if (action == "record_report") {
        auto m = syspulse::collect_metrics(&g_app->prev_cpu, 10);
        syspulse::TelemetrySample sample;
        sample.ts = syspulse::now_epoch();
        sample.cpu_pct = m.cpu_pct;
        sample.ram_used_kb = m.ram_used_kb;
        sample.ram_total_kb = m.ram_total_kb;
        sample.swap_used_kb = m.swap_used_kb;
        sample.overlap_score = m.overlap_score;
        sample.alert_summary = m.overlap_reasons.empty() ? "Healthy" : syspulse::join(m.overlap_reasons, "; ");
        g_app->db->record_telemetry(sample);

        std::ostringstream rep;
        rep << "Health Report [" << m.os_name << "] CPU " << static_cast<int>(m.cpu_pct) << "% | RAM "
            << syspulse::format_kb(m.ram_used_kb) << "/" << syspulse::format_kb(m.ram_total_kb)
            << " | Swap " << syspulse::format_kb(m.swap_used_kb)
            << " | Disk " << syspulse::format_kb(m.disk_used_kb) << "/" << syspulse::format_kb(m.disk_total_kb)
            << " | Overlap " << m.overlap_score << "/100 (" << sample.alert_summary << ")";
        syspulse::append_structured_log(syspulse::action_log_path(), "OK", "REPORT", "syspulse-bar", rep.str());
        push_metrics_to_ui(m);
        push_toast_to_ui("Health Report Recorded", "System snapshot saved to SQLite history and Activity Logs.", "success");
        return;
    }
    if (action == "get_logs") {
        push_logs_to_ui(extract_json_str(json, "source"));
        return;
    }
    if (action == "clear_logs") {
        std::string src = extract_json_str(json, "source");
        std::string path = (src == "daemon") ? syspulse::daemon_log_path() : syspulse::action_log_path();
        syspulse::clear_log_file(path);
        syspulse::append_structured_log(path, "INFO", "SYSTEM", "syspulse-bar", "Log file cleared by user");
        push_logs_to_ui(src);
        push_toast_to_ui("Logs Cleared", "Cleared " + src + " log file.", "info");
        return;
    }
    if (action == "install") {
        std::string src = extract_json_str(json, "source");
        std::string name = extract_json_str(json, "name");
        run_async_command("Install " + src + ":" + name, "PACKAGE", [src, name]() {
            return syspulse::install_package(src, name, true);
        });
        return;
    }
    if (action == "uninstall") {
        std::string src = extract_json_str(json, "source");
        std::string name = extract_json_str(json, "name");
        run_async_command("Uninstall " + src + ":" + name, "PACKAGE", [src, name]() {
            return syspulse::uninstall_package(src, name, true);
        });
        return;
    }
    if (action == "update") {
        std::string src = extract_json_str(json, "source");
        std::string name = extract_json_str(json, "name");
        run_async_command("Update " + src + ":" + name, "PACKAGE", [src, name]() {
            return syspulse::update_package(src, name, true);
        });
        return;
    }
    if (action == "update_all") {
        run_async_command("Update All Packages", "PACKAGE", []() {
            return syspulse::update_all_packages(true);
        });
        return;
    }
    if (action == "service") {
        std::string op = extract_json_str(json, "op");
        std::string unit = extract_json_str(json, "unit");
        std::string scope = extract_json_str(json, "scope");
        run_async_command("Service " + op + " " + unit, "SERVICE", [unit, scope, op]() {
            return syspulse::control_service(unit, scope, op, true);
        });
        return;
    }
}

void show_dashboard(int tab_index = 0) {
    g_app->pending_tab = tab_index;
    gtk_widget_show_all(g_app->window);
    gtk_window_present(GTK_WINDOW(g_app->window));
    if (tab_index >= 0) {
        eval_js("if(window.syspulseSwitchTab) window.syspulseSwitchTab(" + std::to_string(tab_index) + ");");
    }
    if (!g_app->no_auto_rescan || g_app->latest_audit.packages.empty()) {
        trigger_background_audit();
    }
    on_metrics_tick(nullptr);
}

void build_dashboard_window() {
    g_app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_app->window), "SysPulse — Linux System Optimizer & Live Monitor");
    gtk_window_set_default_size(GTK_WINDOW(g_app->window), 1180, 780);
    std::string icon = syspulse::app_icon_path();
    if (!icon.empty()) {
        gtk_window_set_icon_from_file(GTK_WINDOW(g_app->window), icon.c_str(), nullptr);
    }
    g_signal_connect(g_app->window, "delete-event", G_CALLBACK(+[](GtkWidget* w, GdkEvent*, gpointer) -> gboolean {
        gtk_widget_hide(w);
        return TRUE; // Keep running in Top Bar
    }), nullptr);

    WebKitUserContentManager* ucm = webkit_user_content_manager_new();
    webkit_user_content_manager_register_script_message_handler(ucm, "syspulse");
    g_signal_connect(ucm, "script-message-received::syspulse", G_CALLBACK(on_js_message), nullptr);

    g_app->webview = webkit_web_view_new_with_user_content_manager(ucm);
    WebKitSettings* settings = webkit_web_view_get_settings(WEBKIT_WEB_VIEW(g_app->webview));
    webkit_settings_set_enable_javascript(settings, TRUE);
    webkit_settings_set_allow_file_access_from_file_urls(settings, TRUE);
    webkit_settings_set_hardware_acceleration_policy(settings, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);

    // Recover gracefully if WebKitWebProcess ever terminates & store in System Notifications
    g_signal_connect(g_app->webview, "web-process-terminated", G_CALLBACK(+[](WebKitWebView* view, WebKitWebProcessTerminationReason reason, gpointer) {
        std::string reason_str = (reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT)
            ? "WebKitWebProcess exceeded memory limit"
            : "WebKitWebProcess terminated unexpectedly";
        syspulse::append_structured_log(syspulse::action_log_path(), "ERROR", "WEBKIT", "syspulse-bar", reason_str + " — auto-reloading UI");
        if (g_app && g_app->db) {
            g_app->db->add_notification("danger", "WEBKIT", "WebView Process Recovered", reason_str + ". Reloaded automatically.");
        }
        std::string reload_uri = "file://" + syspulse::ui_assets_dir() + "/index.html";
        webkit_web_view_load_uri(view, reload_uri.c_str());
    }), nullptr);

    // Block remote navigations; keep UI strictly local
    g_signal_connect(g_app->webview, "decide-policy", G_CALLBACK(+[](WebKitWebView*, WebKitPolicyDecision* dec, WebKitPolicyDecisionType type, gpointer) -> gboolean {
        if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
            WebKitNavigationPolicyDecision* nav = WEBKIT_NAVIGATION_POLICY_DECISION(dec);
            WebKitURIRequest* req = webkit_navigation_action_get_request(webkit_navigation_policy_decision_get_navigation_action(nav));
            const gchar* uri = webkit_uri_request_get_uri(req);
            if (uri && std::strncmp(uri, "file://", 7) != 0) {
                webkit_policy_decision_ignore(dec);
                return TRUE;
            }
        }
        return FALSE;
    }), nullptr);

    gtk_container_add(GTK_CONTAINER(g_app->window), g_app->webview);

    std::string html_uri = "file://" + syspulse::ui_assets_dir() + "/index.html";
    webkit_web_view_load_uri(WEBKIT_WEB_VIEW(g_app->webview), html_uri.c_str());
}

void build_tray_indicator() {
    std::string icon = syspulse::app_icon_path();
    std::string icon_dir = icon.empty() ? "" : std::filesystem::path(icon).parent_path().string();
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    if (!icon_dir.empty()) {
        g_app->indicator = app_indicator_new_with_path(
            "syspulse-bar",
            "syspulse",
            APP_INDICATOR_CATEGORY_SYSTEM_SERVICES,
            icon_dir.c_str());
        app_indicator_set_icon_theme_path(g_app->indicator, icon_dir.c_str());
        app_indicator_set_icon_full(g_app->indicator, "syspulse", "SysPulse");
    } else {
        g_app->indicator = app_indicator_new(
            "syspulse-bar",
            "utilities-system-monitor",
            APP_INDICATOR_CATEGORY_SYSTEM_SERVICES);
    }
#pragma GCC diagnostic pop
    app_indicator_set_status(g_app->indicator, APP_INDICATOR_STATUS_ACTIVE);
    app_indicator_set_label(g_app->indicator, "RAM -- | CPU --%", "RAM 99.9/99.9G (100%) | CPU 100%");

    GtkWidget* menu = gtk_menu_new();

    g_app->menu_status_item = gtk_menu_item_new_with_label("SysPulse Live System Monitor");
    gtk_widget_set_sensitive(g_app->menu_status_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_status_item);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    g_app->menu_ram_item = gtk_menu_item_new_with_label("RAM: ...");
    gtk_widget_set_sensitive(g_app->menu_ram_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_ram_item);

    g_app->menu_cpu_item = gtk_menu_item_new_with_label("CPU: ...");
    gtk_widget_set_sensitive(g_app->menu_cpu_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_cpu_item);

    g_app->menu_swap_item = gtk_menu_item_new_with_label("Swap: ...");
    gtk_widget_set_sensitive(g_app->menu_swap_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_swap_item);

    g_app->menu_disk_item = gtk_menu_item_new_with_label("Disk: ...");
    gtk_widget_set_sensitive(g_app->menu_disk_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_disk_item);

    g_app->menu_overlap_item = gtk_menu_item_new_with_label("Overlap: ...");
    gtk_widget_set_sensitive(g_app->menu_overlap_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_overlap_item);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* top_hdr = gtk_menu_item_new_with_label("Top Memory Consumers:");
    gtk_widget_set_sensitive(top_hdr, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), top_hdr);

    for (size_t i = 0; i < g_app->menu_top_items.size(); ++i) {
        g_app->menu_top_items[i] = gtk_menu_item_new_with_label("...");
        g_signal_connect(g_app->menu_top_items[i], "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(0); }), nullptr);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_top_items[i]);
    }

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* open_dash = gtk_menu_item_new_with_label("Open Live Health & Graph");
    g_signal_connect(open_dash, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(0); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_dash);

    GtkWidget* open_dup = gtk_menu_item_new_with_label("Software & Duplicates");
    g_signal_connect(open_dup, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(1); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_dup);

    GtkWidget* open_svc = gtk_menu_item_new_with_label("Background Services");
    g_signal_connect(open_svc, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(2); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_svc);

    GtkWidget* open_notif = gtk_menu_item_new_with_label("Notifications");
    g_signal_connect(open_notif, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(8); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_notif);

    // Compact "More Tools" submenu to keep popup height fixed & tidy
    GtkWidget* more_item = gtk_menu_item_new_with_label("More Tools");
    GtkWidget* more_sub = gtk_menu_new();

    GtkWidget* open_startup = gtk_menu_item_new_with_label("Startup Apps");
    g_signal_connect(open_startup, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(5); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_sub), open_startup);

    GtkWidget* open_cron = gtk_menu_item_new_with_label("Cron Jobs");
    g_signal_connect(open_cron, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(6); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_sub), open_cron);

    GtkWidget* open_storage = gtk_menu_item_new_with_label("Storage & Cleanup");
    g_signal_connect(open_storage, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(7); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_sub), open_storage);

    GtkWidget* open_logs = gtk_menu_item_new_with_label("Activity Logs");
    g_signal_connect(open_logs, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(3); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_sub), open_logs);

    GtkWidget* open_settings = gtk_menu_item_new_with_label("Settings");
    g_signal_connect(open_settings, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(4); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_sub), open_settings);

    gtk_widget_show_all(more_sub);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(more_item), more_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), more_item);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* act_rescan = gtk_menu_item_new_with_label("Rescan System Now");
    g_signal_connect(act_rescan, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { trigger_background_audit(); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), act_rescan);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* quit_item = gtk_menu_item_new_with_label("Quit SysPulse Bar");
    g_signal_connect(quit_item, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { gtk_main_quit(); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), quit_item);

    gtk_widget_show_all(menu);
    app_indicator_set_menu(g_app->indicator, GTK_MENU(menu));
}

void setup_ipc_listener() {
    std::string path = gui_socket_path();
    unlink(path.c_str());

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        close(fd);
        return;
    }
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return;
    }

    g_app->ipc_fd = fd;
    GIOChannel* ch = g_io_channel_unix_new(fd);
    g_io_add_watch(ch, G_IO_IN, +[](GIOChannel*, GIOCondition, gpointer) -> gboolean {
        int client = accept(g_app->ipc_fd, nullptr, nullptr);
        if (client >= 0) {
            char buf[64]{};
            ssize_t n = read(client, buf, sizeof(buf) - 1);
            close(client);
            if (n > 0) {
                std::string msg(buf, static_cast<size_t>(n));
                int tab = 0;
                if (msg.rfind("OPEN:", 0) == 0) {
                    tab = std::atoi(msg.substr(5).c_str());
                }
                show_dashboard(tab);
            }
        }
        return TRUE;
    }, nullptr);
    g_io_channel_unref(ch);
}

} // namespace

int main(int argc, char** argv) {
    // Prevent Wayland DMABUF/EGL WebKitWebProcess SIGABRT crashes
    setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
    setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", 0);

    bool open_on_start = false;
    int initial_tab = 0;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--open") open_on_start = true;
        else if (arg == "--tab" && i + 1 < argc) {
            initial_tab = std::atoi(argv[++i]);
            open_on_start = true;
        } else if (arg == "--help" || arg == "-h") {
            std::printf("Usage: syspulse-bar [--open] [--tab N]\n");
            return 0;
        }
    }

    if (notify_existing_instance(open_on_start ? initial_tab : 0)) {
        return 0;
    }

    g_set_prgname("syspulse-bar");
    g_set_application_name("SysPulse Optimizer");
    gtk_init(&argc, &argv);

    AppState state;
    g_app = &state;
    state.db = std::make_unique<syspulse::Database>(syspulse::db_path());
    state.prev_cpu = syspulse::read_cpu_snapshot();

    build_tray_indicator();
    build_dashboard_window();
    setup_ipc_listener();
    trigger_background_audit();
    on_metrics_tick(nullptr);
    g_timeout_add_seconds(2, on_metrics_tick, nullptr);

    if (open_on_start) {
        show_dashboard(initial_tab);
    }

    gtk_main();

    if (state.ipc_fd >= 0) {
        close(state.ipc_fd);
        unlink(gui_socket_path().c_str());
    }
    return 0;
}
