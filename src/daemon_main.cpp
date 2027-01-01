#include "syspulse/common.hpp"
#include "syspulse/db.hpp"
#include "syspulse/metrics.hpp"
#include "syspulse/packages.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <thread>
#include <unordered_map>

namespace {
std::atomic<bool> g_running{true};

void handle_signal(int) {
    g_running.store(false);
}
} // namespace

int main(int argc, char** argv) {
    bool run_once = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--once") run_once = true;
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    syspulse::Database db(syspulse::db_path());
    if (!db.is_open()) {
        syspulse::append_structured_log(syspulse::daemon_log_path(), "ERROR", "DATABASE", "syspulsed", "Failed to open DB: " + db.last_error());
        std::cerr << "syspulsed: failed to open DB: " << db.last_error() << "\n";
        return 1;
    }
    syspulse::append_structured_log(syspulse::daemon_log_path(), "INFO", "SYSTEM", "syspulsed", "Background telemetry & process tracker started");

    syspulse::CpuSnapshot prev_cpu = syspulse::read_cpu_snapshot();
    std::unordered_map<int, uint64_t> prev_proc_ticks;
    int64_t last_telemetry_ts = 0;

    while (g_running.load()) {
        int64_t now = syspulse::now_epoch();
        auto procs = syspulse::list_all_processes();

        // Record active processes in SQLite usage history
        for (const auto& p : procs) {
            if (p.rss_kb < 1024) continue; // skip tiny kernel/idle threads
            uint64_t prev_t = 0;
            auto it = prev_proc_ticks.find(p.pid);
            if (it != prev_proc_ticks.end() && p.cpu_ticks >= it->second) {
                prev_t = it->second;
            }
            double delta_sec = static_cast<double>(p.cpu_ticks - prev_t) / 100.0;
            prev_proc_ticks[p.pid] = p.cpu_ticks;

            std::string norm = syspulse::normalize_package_key(p.name);
            db.record_app_sighting(p.name, "proc", delta_sec, p.rss_kb, now);
            if (norm != syspulse::to_lower(p.name)) {
                db.record_app_sighting(norm, "proc-norm", delta_sec, p.rss_kb, now);
            }
        }

        // Snapshot system telemetry every 60 seconds (or immediately on --once)
        if (run_once || (now - last_telemetry_ts >= 60)) {
            auto m = syspulse::collect_metrics(&prev_cpu, 10);
            syspulse::TelemetrySample sample;
            sample.ts = now;
            sample.cpu_pct = m.cpu_pct;
            sample.ram_used_kb = m.ram_used_kb;
            sample.ram_total_kb = m.ram_total_kb;
            sample.swap_used_kb = m.swap_used_kb;
            sample.overlap_score = m.overlap_score;
            sample.alert_summary = syspulse::join(m.overlap_reasons, "; ");
            db.record_telemetry(sample);
            std::string snap_msg = "CPU " + std::to_string(static_cast<int>(m.cpu_pct)) + "% | RAM " +
                                   syspulse::format_kb(m.ram_used_kb) + "/" + syspulse::format_kb(m.ram_total_kb) +
                                   " | Swap " + syspulse::format_kb(m.swap_used_kb) +
                                   " | Overlap " + std::to_string(m.overlap_score) + "/100";
            if (m.is_overlapping) {
                syspulse::append_structured_log(
                    syspulse::daemon_log_path(),
                    "WARN",
                    "OVERLAP",
                    "syspulsed",
                    snap_msg + " — " + sample.alert_summary);
            } else {
                syspulse::append_structured_log(
                    syspulse::daemon_log_path(),
                    "INFO",
                    "TELEMETRY",
                    "syspulsed",
                    snap_msg);
            }
            last_telemetry_ts = now;
        }

        if (run_once) break;
        for (int i = 0; i < 15 && g_running.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }

    return 0;
}
