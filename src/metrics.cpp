#include "syspulse/metrics.hpp"
#include "syspulse/common.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <thread>
#include <unordered_map>
#include <unistd.h>

namespace fs = std::filesystem;

namespace syspulse {

CpuSnapshot read_cpu_snapshot() {
    CpuSnapshot snap;
    std::ifstream ifs("/proc/stat");
    std::string line;
    if (std::getline(ifs, line)) {
        std::istringstream iss(line);
        std::string cpu_label;
        iss >> cpu_label;
        uint64_t val = 0;
        std::vector<uint64_t> cols;
        while (iss >> val) cols.push_back(val);
        for (uint64_t v : cols) snap.total += v;
        if (cols.size() >= 4) snap.idle += cols[3];
        if (cols.size() >= 5) snap.idle += cols[4]; // iowait
    }
    return snap;
}

double compute_cpu_percent(const CpuSnapshot& prev, const CpuSnapshot& curr) {
    if (curr.total <= prev.total) return 0.0;
    uint64_t total_diff = curr.total - prev.total;
    uint64_t idle_diff = (curr.idle >= prev.idle) ? (curr.idle - prev.idle) : 0;
    if (total_diff == 0) return 0.0;
    double used = static_cast<double>(total_diff - idle_diff);
    return std::clamp((used * 100.0) / static_cast<double>(total_diff), 0.0, 100.0);
}

namespace {

bool is_numeric(const std::string& s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

void read_meminfo(SystemMetrics& m) {
    std::ifstream ifs("/proc/meminfo");
    std::string line;
    while (std::getline(ifs, line)) {
        std::istringstream iss(line);
        std::string key;
        uint64_t val = 0;
        iss >> key >> val;
        if (key == "MemTotal:") m.ram_total_kb = val;
        else if (key == "MemAvailable:") m.ram_available_kb = val;
        else if (key == "SwapTotal:") m.swap_total_kb = val;
        else if (key == "SwapFree:") m.swap_free_kb = val;
    }
    m.ram_used_kb = (m.ram_total_kb > m.ram_available_kb) ? (m.ram_total_kb - m.ram_available_kb) : 0;
    m.ram_used_pct = m.ram_total_kb > 0 ? (static_cast<double>(m.ram_used_kb) * 100.0 / static_cast<double>(m.ram_total_kb)) : 0.0;
    m.swap_used_kb = (m.swap_total_kb > m.swap_free_kb) ? (m.swap_total_kb - m.swap_free_kb) : 0;
}

void read_load_and_uptime(SystemMetrics& m) {
    {
        std::ifstream ifs("/proc/loadavg");
        ifs >> m.load_1m >> m.load_5m >> m.load_15m;
    }
    {
        std::ifstream ifs("/proc/uptime");
        ifs >> m.uptime_sec;
    }
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    m.cpu_cores = cores > 0 ? static_cast<int>(cores) : 1;

    struct utsname uts{};
    if (uname(&uts) == 0) {
        m.hostname = uts.nodename;
        m.kernel_version = uts.release;
        m.arch = uts.machine;
    }

    std::ifstream osf("/etc/os-release");
    std::string line;
    while (std::getline(osf, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string val = line.substr(12);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            m.os_name = val;
            break;
        }
    }
    if (m.os_name.empty()) m.os_name = "Linux";

    struct statvfs vfs{};
    if (statvfs("/", &vfs) == 0 && vfs.f_frsize > 0) {
        uint64_t total_b = static_cast<uint64_t>(vfs.f_blocks) * vfs.f_frsize;
        uint64_t avail_b = static_cast<uint64_t>(vfs.f_bavail) * vfs.f_frsize;
        uint64_t free_b = static_cast<uint64_t>(vfs.f_bfree) * vfs.f_frsize;
        m.disk_total_kb = total_b / 1024ULL;
        m.disk_free_kb = avail_b / 1024ULL;
        m.disk_used_kb = (total_b > free_b) ? ((total_b - free_b) / 1024ULL) : 0;
    }
}

bool read_proc_entry(int pid, ProcessInfo& p) {
    std::string base = "/proc/" + std::to_string(pid);
    std::ifstream comm_f(base + "/comm");
    if (!std::getline(comm_f, p.name)) return false;
    p.name = trim(p.name);
    p.pid = pid;

    std::ifstream status_f(base + "/status");
    std::string line;
    while (std::getline(status_f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream iss(line.substr(6));
            iss >> p.rss_kb;
            break;
        }
    }

    std::ifstream stat_f(base + "/stat");
    std::string stat_line;
    if (std::getline(stat_f, stat_line)) {
        auto rparen = stat_line.rfind(')');
        if (rparen != std::string::npos && rparen + 2 < stat_line.size()) {
            std::istringstream iss(stat_line.substr(rparen + 2));
            std::string state;
            iss >> state;
            // fields after state: ppid(4)..majflt(12), utime(14), stime(15)
            std::string tok;
            uint64_t utime = 0, stime = 0;
            for (int field = 4; field <= 15; ++field) {
                if (!(iss >> tok)) break;
                if (field == 14) utime = std::strtoull(tok.c_str(), nullptr, 10);
                else if (field == 15) stime = std::strtoull(tok.c_str(), nullptr, 10);
            }
            p.cpu_ticks = utime + stime;
        }
    }

    std::ifstream cmd_f(base + "/cmdline");
    std::string raw_cmd;
    if (std::getline(cmd_f, raw_cmd)) {
        for (char& c : raw_cmd) {
            if (c == '\0') c = ' ';
        }
        p.cmdline = trim(raw_cmd);
        if (p.cmdline.size() > 120) p.cmdline = p.cmdline.substr(0, 117) + "...";
    }
    return true;
}

void evaluate_overlap(SystemMetrics& m, const std::vector<ProcessInfo>& procs) {
    int score = 0;

    if (m.ram_used_pct >= 85.0) {
        score += 40;
        m.overlap_reasons.push_back("High RAM saturation (" + std::to_string(static_cast<int>(m.ram_used_pct)) + "% used)");
    } else if (m.ram_used_pct >= 70.0) {
        score += 20;
        m.overlap_reasons.push_back("Elevated RAM usage (" + std::to_string(static_cast<int>(m.ram_used_pct)) + "% used)");
    }

    if (m.swap_used_kb >= 512ULL * 1024ULL) {
        score += 25;
        m.overlap_reasons.push_back("Active swap thrashing (" + format_kb(m.swap_used_kb) + " in swap)");
    }

    if (m.load_1m > static_cast<double>(m.cpu_cores) * 0.85) {
        score += 25;
        m.overlap_reasons.push_back("CPU load contention (" + std::to_string(m.load_1m).substr(0, 4) + " across " + std::to_string(m.cpu_cores) + " cores)");
    }

    // Detect competing heavy server / daemon stacks running simultaneously
    std::vector<std::string> heavy_daemons;
    static const std::vector<std::string> watch_daemons = {
        "mysqld", "postgres", "redis-server", "mongod", "dockerd", "containerd",
        "nginx", "apache2", "php-fpm", "anydesk", "snapd"
    };
    std::unordered_map<std::string, int> name_counts;
    for (const auto& p : procs) {
        std::string low = to_lower(p.name);
        name_counts[low]++;
        for (const auto& wd : watch_daemons) {
            if (low.find(wd) != std::string::npos) {
                if (std::find(heavy_daemons.begin(), heavy_daemons.end(), wd) == heavy_daemons.end()) {
                    heavy_daemons.push_back(wd);
                }
            }
        }
    }

    if (heavy_daemons.size() >= 4) {
        score += 25;
        m.overlap_reasons.push_back("Multiple background daemons active simultaneously (" + join(heavy_daemons, ", ") + ")");
    }

    int multi_heavy = 0;
    for (const auto& p : procs) {
        if (p.rss_kb > 300ULL * 1024ULL) multi_heavy++;
    }
    if (multi_heavy >= 5) {
        score += 15;
        m.overlap_reasons.push_back(std::to_string(multi_heavy) + " heavy processes (>300 MB RSS each) competing for RAM");
    }

    m.overlap_score = std::clamp(score, 0, 100);
    m.is_overlapping = (m.overlap_score >= 35);
}

} // namespace

std::vector<ProcessInfo> list_all_processes() {
    std::vector<ProcessInfo> procs;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        if (!entry.is_directory(ec)) continue;
        std::string fname = entry.path().filename().string();
        if (!is_numeric(fname)) continue;
        int pid = std::atoi(fname.c_str());
        if (pid <= 0) continue;
        ProcessInfo p;
        if (read_proc_entry(pid, p)) {
            procs.push_back(std::move(p));
        }
    }
    return procs;
}

SystemMetrics collect_fast_metrics(CpuSnapshot* prev_cpu_opt) {
    SystemMetrics m;
    CpuSnapshot snap1 = prev_cpu_opt ? *prev_cpu_opt : read_cpu_snapshot();
    if (!prev_cpu_opt || prev_cpu_opt->total == 0) {
        snap1 = read_cpu_snapshot();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    CpuSnapshot snap2 = read_cpu_snapshot();
    m.cpu_pct = compute_cpu_percent(snap1, snap2);
    if (prev_cpu_opt) *prev_cpu_opt = snap2;

    read_meminfo(m);
    read_load_and_uptime(m);
    return m;
}

SystemMetrics collect_metrics(CpuSnapshot* prev_cpu_opt, int top_n) {
    SystemMetrics m;
    CpuSnapshot snap1 = prev_cpu_opt ? *prev_cpu_opt : read_cpu_snapshot();
    if (!prev_cpu_opt || prev_cpu_opt->total == 0) {
        snap1 = read_cpu_snapshot();
        std::this_thread::sleep_for(std::chrono::milliseconds(140));
    }
    CpuSnapshot snap2 = read_cpu_snapshot();
    m.cpu_pct = compute_cpu_percent(snap1, snap2);
    if (prev_cpu_opt) *prev_cpu_opt = snap2;

    read_meminfo(m);
    read_load_and_uptime(m);

    auto procs = list_all_processes();
    m.process_count = static_cast<int>(procs.size());
    evaluate_overlap(m, procs);

    std::sort(procs.begin(), procs.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
        return a.rss_kb > b.rss_kb;
    });
    if (static_cast<int>(procs.size()) > top_n) {
        procs.resize(static_cast<size_t>(top_n));
    }
    m.top_processes = std::move(procs);
    return m;
}

} // namespace syspulse
