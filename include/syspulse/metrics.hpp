#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace syspulse {

struct CpuSnapshot {
    uint64_t total = 0;
    uint64_t idle = 0;
};

struct ProcessInfo {
    int pid = 0;
    std::string name;
    std::string cmdline;
    uint64_t rss_kb = 0;
    uint64_t cpu_ticks = 0;
    double cpu_pct = 0.0;
};

struct SystemMetrics {
    uint64_t ram_total_kb = 0;
    uint64_t ram_available_kb = 0;
    uint64_t ram_used_kb = 0;
    double ram_used_pct = 0.0;

    uint64_t swap_total_kb = 0;
    uint64_t swap_free_kb = 0;
    uint64_t swap_used_kb = 0;

    double cpu_pct = 0.0;
    double load_1m = 0.0;
    double load_5m = 0.0;
    double load_15m = 0.0;
    double uptime_sec = 0.0;
    int cpu_cores = 1;
    int process_count = 0;

    std::string hostname;
    std::string os_name;
    std::string kernel_version;
    std::string arch;
    uint64_t disk_total_kb = 0;
    uint64_t disk_used_kb = 0;
    uint64_t disk_free_kb = 0;

    int overlap_score = 0;
    bool is_overlapping = false;
    std::vector<std::string> overlap_reasons;
    std::vector<ProcessInfo> top_processes;
};

CpuSnapshot read_cpu_snapshot();
double compute_cpu_percent(const CpuSnapshot& prev, const CpuSnapshot& curr);

SystemMetrics collect_fast_metrics(CpuSnapshot* prev_cpu_opt = nullptr);
SystemMetrics collect_metrics(CpuSnapshot* prev_cpu_opt = nullptr, int top_n = 15);
std::vector<ProcessInfo> list_all_processes();

} // namespace syspulse
