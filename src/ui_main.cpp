#include "syspulse/common.hpp"
#include "syspulse/db.hpp"
#include "syspulse/metrics.hpp"
#include "syspulse/packages.hpp"
#include "syspulse/services.hpp"

#include <gtk/gtk.h>
#include <libayatana-appindicator/app-indicator.h>
#include <webkit2/webkit2.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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
    std::mutex data_mutex;

    int ipc_fd = -1;
    int pending_tab = 0;

    AppIndicator* indicator = nullptr;
    GtkWidget* menu_status_item = nullptr;
    GtkWidget* menu_ram_item = nullptr;
    GtkWidget* menu_cpu_item = nullptr;
    GtkWidget* menu_overlap_item = nullptr;

    GtkWidget* window = nullptr;
    GtkWidget* webview = nullptr;

    std::atomic<bool> task_busy{false};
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

void trigger_background_audit() {
    if (g_app->task_busy.exchange(true)) return;
    std::thread([]() {
        auto usage = g_app->db->load_app_usage();
        auto audit = syspulse::audit_installed_software(usage, 14);
        auto svcs = syspulse::list_running_services();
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
        }
        g_idle_add([](gpointer) -> gboolean {
            push_audit_to_ui();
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
                : (p->label + " failed (exit " + std::to_string(p->res.exit_code) + "). Check Activity Logs.");
            push_toast_to_ui(ok ? "Completed" : "Action Failed", summary, ok ? "success" : "danger");
            g_app->task_busy.store(false);
            trigger_background_audit();
            delete p;
            return G_SOURCE_REMOVE;
        }, payload);
    }).detach();
}

gboolean on_metrics_tick(gpointer) {
    auto m = syspulse::collect_metrics(&g_app->prev_cpu, 15);
    {
        std::lock_guard<std::mutex> lk(g_app->data_mutex);
        g_app->latest_metrics = m;
    }

    std::ostringstream bar_lbl;
    bar_lbl << std::fixed << std::setprecision(1);
    double ram_used_gb = static_cast<double>(m.ram_used_kb) / (1024.0 * 1024.0);
    double ram_tot_gb = static_cast<double>(m.ram_total_kb) / (1024.0 * 1024.0);
    bar_lbl << "RAM " << ram_used_gb << "/" << ram_tot_gb << "G ("
            << static_cast<int>(m.ram_used_pct) << "%) | CPU "
            << static_cast<int>(m.cpu_pct) << "%";

    app_indicator_set_label(g_app->indicator, bar_lbl.str().c_str(), "RAM 99.9/99.9G (100%) | CPU 100%");

    if (g_app->menu_ram_item) {
        std::string s = "RAM: " + syspulse::format_kb(m.ram_used_kb) + " / " + syspulse::format_kb(m.ram_total_kb) +
                        "  |  Swap: " + syspulse::format_kb(m.swap_used_kb);
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_ram_item), s.c_str());
    }
    if (g_app->menu_cpu_item) {
        std::ostringstream cs;
        cs << std::fixed << std::setprecision(1) << "CPU: " << m.cpu_pct << "%  |  Load: " << m.load_1m << " (" << m.cpu_cores << " cores)";
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_cpu_item), cs.str().c_str());
    }
    if (g_app->menu_overlap_item) {
        std::string os = "Overlap Score: " + std::to_string(m.overlap_score) + "/100 " +
                         (m.is_overlapping ? "[HIGH CONTENTION]" : "[Healthy]");
        gtk_menu_item_set_label(GTK_MENU_ITEM(g_app->menu_overlap_item), os.c_str());
    }

    if (g_app->window && gtk_widget_get_visible(g_app->window)) {
        push_metrics_to_ui(m);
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
        push_logs_to_ui("actions");
        if (g_app->pending_tab > 0) {
            eval_js("if(window.syspulseSwitchTab) window.syspulseSwitchTab(" + std::to_string(g_app->pending_tab) + ");");
            g_app->pending_tab = 0;
        }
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
    trigger_background_audit();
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

    g_app->menu_overlap_item = gtk_menu_item_new_with_label("Overlap: ...");
    gtk_widget_set_sensitive(g_app->menu_overlap_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_app->menu_overlap_item);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* open_dash = gtk_menu_item_new_with_label("Open Live Health & Reports");
    g_signal_connect(open_dash, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(0); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_dash);

    GtkWidget* open_dup = gtk_menu_item_new_with_label("Software & Duplicates");
    g_signal_connect(open_dup, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(1); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_dup);

    GtkWidget* open_svc = gtk_menu_item_new_with_label("Background Services");
    g_signal_connect(open_svc, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(2); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_svc);

    GtkWidget* open_logs = gtk_menu_item_new_with_label("Activity Logs");
    g_signal_connect(open_logs, "activate", G_CALLBACK(+[](GtkMenuItem*, gpointer) { show_dashboard(3); }), nullptr);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_logs);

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
