#include "syspulse/packages.hpp"
#include "syspulse/metrics.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace syspulse {

std::string normalize_package_key(const std::string& name) {
    std::string k = to_lower(trim(name));
    // Handle reverse-DNS flatpak IDs like org.gnome.Calculator -> calculator
    auto dot = k.rfind('.');
    if (dot != std::string::npos && (k.rfind("org.", 0) == 0 || k.rfind("com.", 0) == 0 || k.rfind("io.", 0) == 0 || k.rfind("net.", 0) == 0)) {
        k = k.substr(dot + 1);
    }

    static const std::vector<std::string> suffixes = {
        "-ide-snap", "-desktop", "-snap", "-bin", "-ce", "-oss", "-gtk", "-app"
    };
    for (const auto& suf : suffixes) {
        if (k.size() > suf.size() + 2 && k.rfind(suf) == k.size() - suf.size()) {
            k.erase(k.size() - suf.size());
        }
    }

    // Group snap base / gnome runtime versions together as families
    if (k.rfind("core", 0) == 0 && k.size() <= 7) return "snap-core-base";
    if (k.rfind("gnome-", 0) == 0 && k.find("2") != std::string::npos) return "snap-gnome-runtime";
    if (k == "antigravity-ide") return "antigravity";

    return k;
}

namespace {

int64_t file_last_access_or_mod(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return 0;
    return static_cast<int64_t>(std::max(st.st_atime, st.st_mtime));
}

std::string resolve_binary_candidate(const std::string& name) {
    static const std::vector<std::string> dirs = {
        "/usr/bin/", "/bin/", "/usr/local/bin/", home_dir() + "/.local/bin/", "/snap/bin/"
    };
    std::error_code ec;
    for (const auto& d : dirs) {
        std::string p = d + name;
        if (fs::exists(p, ec)) return p;
    }
    return "";
}

std::vector<InstalledPackage> scan_apt_manual() {
    std::vector<InstalledPackage> out;
    if (!command_exists("apt-mark") || !command_exists("dpkg-query")) return out;

    auto manual_res = run_shell("apt-mark showmanual 2>/dev/null");
    if (manual_res.exit_code != 0) return out;
    std::unordered_set<std::string> manual_set;
    for (const auto& line : split_lines(manual_res.output)) {
        std::string pkg = trim(line);
        if (!pkg.empty()) manual_set.insert(pkg);
    }

    auto dpkg_res = run_shell("dpkg-query -W -f='${Package}\\t${Version}\\t${Installed-Size}\\t${db:Status-Abbrev}\\t${binary:Summary}\\n' 2>/dev/null");
    for (const auto& line : split_lines(dpkg_res.output)) {
        std::vector<std::string> cols;
        std::istringstream iss(line);
        std::string field;
        while (std::getline(iss, field, '\t')) cols.push_back(field);
        if (cols.size() < 4) continue;
        std::string pkg = trim(cols[0]);
        std::string status = trim(cols[3]);
        if (status.rfind("ii", 0) != 0) continue;
        if (manual_set.find(pkg) == manual_set.end()) continue;

        InstalledPackage p;
        p.name = pkg;
        p.source = "apt";
        p.version = trim(cols[1]);
        p.size_kb = std::strtoull(cols[2].c_str(), nullptr, 10);
        p.summary = cols.size() >= 5 ? trim(cols[4]) : "";
        p.binary_path = resolve_binary_candidate(pkg);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<InstalledPackage> scan_snaps() {
    std::vector<InstalledPackage> out;
    if (!command_exists("snap")) return out;
    auto res = run_shell("snap list 2>/dev/null");
    auto lines = split_lines(res.output);
    for (size_t i = 1; i < lines.size(); ++i) {
        auto cols = split_ws(lines[i]);
        if (cols.size() < 3) continue;
        InstalledPackage p;
        p.name = cols[0];
        p.source = "snap";
        p.version = cols[1];
        p.summary = "Snap (" + (cols.size() >= 5 ? cols[4] : "canonical") + ")";
        std::string snap_bin = "/snap/bin/" + p.name;
        std::error_code ec;
        if (fs::exists(snap_bin, ec)) p.binary_path = snap_bin;

        // Estimate snap squashfs size from /var/lib/snapd/snaps/<name>_*.snap
        std::string snap_dir = "/var/lib/snapd/snaps";
        if (fs::exists(snap_dir, ec)) {
            for (const auto& f : fs::directory_iterator(snap_dir, ec)) {
                std::string fn = f.path().filename().string();
                if (fn.rfind(p.name + "_", 0) == 0 && fn.rfind(".snap") != std::string::npos) {
                    p.size_kb += static_cast<uint64_t>(f.file_size(ec) / 1024ULL);
                }
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<InstalledPackage> scan_flatpaks() {
    std::vector<InstalledPackage> out;
    if (!command_exists("flatpak")) return out;
    auto res = run_shell("flatpak list --app --columns=application,name,version 2>/dev/null");
    for (const auto& line : split_lines(res.output)) {
        std::vector<std::string> cols;
        std::istringstream iss(line);
        std::string field;
        while (std::getline(iss, field, '\t')) cols.push_back(field);
        if (cols.empty()) continue;
        InstalledPackage p;
        p.name = trim(cols[0]);
        p.source = "flatpak";
        p.summary = cols.size() >= 2 ? trim(cols[1]) : "";
        p.version = cols.size() >= 3 ? trim(cols[2]) : "";
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<InstalledPackage> scan_local_bins() {
    std::vector<InstalledPackage> out;
    std::vector<std::string> dirs = { home_dir() + "/.local/bin", "/usr/local/bin" };
    std::error_code ec;
    for (const auto& d : dirs) {
        if (!fs::exists(d, ec)) continue;
        for (const auto& entry : fs::directory_iterator(d, ec)) {
            std::string fn = entry.path().filename().string();
            if (fn == "syspulse" || fn == "syspulsed" || fn == "syspulse-bar") continue;
            InstalledPackage p;
            p.name = fn;
            p.source = "local-bin";
            p.version = "binary";
            p.binary_path = entry.path().string();
            p.summary = "Standalone executable in " + d;
            std::error_code sz_ec;
            uintmax_t fsz = fs::file_size(entry.path(), sz_ec);
            if (!sz_ec && fsz != static_cast<uintmax_t>(-1)) {
                p.size_kb = static_cast<uint64_t>(fsz / 1024ULL);
            }
            out.push_back(std::move(p));
        }
    }
    return out;
}

} // namespace

SoftwareAudit audit_installed_software(
    const std::unordered_map<std::string, AppUsageRecord>& usage_db,
    int unused_threshold_days) {
    SoftwareAudit audit;

    auto apts = scan_apt_manual();
    auto snaps = scan_snaps();
    auto flatpaks = scan_flatpaks();
    auto locals = scan_local_bins();

    audit.apt_count = static_cast<int>(apts.size());
    audit.snap_count = static_cast<int>(snaps.size());
    audit.flatpak_count = static_cast<int>(flatpaks.size());
    audit.local_bin_count = static_cast<int>(locals.size());

    auto append_all = [&](std::vector<InstalledPackage>& src) {
        audit.packages.insert(audit.packages.end(),
                              std::make_move_iterator(src.begin()),
                              std::make_move_iterator(src.end()));
    };
    append_all(apts);
    append_all(snaps);
    append_all(flatpaks);
    append_all(locals);

    // Check currently running processes
    auto running_procs = list_all_processes();
    std::unordered_set<std::string> running_names;
    for (const auto& pr : running_procs) {
        running_names.insert(to_lower(pr.name));
        running_names.insert(normalize_package_key(pr.name));
    }

    int64_t now = now_epoch();
    int64_t cutoff = now - static_cast<int64_t>(unused_threshold_days) * 86400LL;

    std::unordered_map<std::string, std::vector<size_t>> dup_buckets;

    for (size_t i = 0; i < audit.packages.size(); ++i) {
        auto& pkg = audit.packages[i];
        std::string low_name = to_lower(pkg.name);
        std::string norm = normalize_package_key(pkg.name);

        if (running_names.count(low_name) || running_names.count(norm)) {
            pkg.is_running = true;
            pkg.last_used_ts = now;
        }

        auto it = usage_db.find(low_name);
        if (it != usage_db.end()) {
            pkg.last_used_ts = std::max(pkg.last_used_ts, it->second.last_seen);
        }
        auto it_norm = usage_db.find(norm);
        if (it_norm != usage_db.end()) {
            pkg.last_used_ts = std::max(pkg.last_used_ts, it_norm->second.last_seen);
        }

        if (pkg.last_used_ts == 0 && !pkg.binary_path.empty()) {
            pkg.last_used_ts = file_last_access_or_mod(pkg.binary_path);
        }

        if (pkg.is_running) {
            pkg.usage_status = "active";
            pkg.is_unused = false;
        } else if (pkg.last_used_ts > 0 && pkg.last_used_ts >= cutoff) {
            pkg.usage_status = "recent";
            pkg.is_unused = false;
        } else {
            pkg.usage_status = "unused";
            pkg.is_unused = true;
        }

        dup_buckets[norm].push_back(i);
    }

    for (auto& [key, indices] : dup_buckets) {
        if (indices.size() > 1) {
            // Confirm either multiple ecosystems or known runtime family overlap
            std::set<std::string> sources;
            for (size_t idx : indices) sources.insert(audit.packages[idx].source);
            bool is_family = (key == "snap-core-base" || key == "snap-gnome-runtime" || sources.size() > 1 || indices.size() >= 2);
            if (is_family) {
                DuplicateGroup grp;
                grp.canonical_name = key;
                for (size_t idx : indices) {
                    audit.packages[idx].is_duplicate = true;
                    audit.packages[idx].duplicate_group = key;
                    grp.entries.push_back(audit.packages[idx]);
                }
                audit.duplicates.push_back(std::move(grp));
            }
        }
    }

    for (const auto& pkg : audit.packages) {
        if (pkg.is_unused) {
            audit.unused_packages.push_back(pkg);
            audit.reclaimable_unused_kb += pkg.size_kb;
        }
    }

    std::sort(audit.unused_packages.begin(), audit.unused_packages.end(),
              [](const InstalledPackage& a, const InstalledPackage& b) {
                  return a.size_kb > b.size_kb;
              });

    return audit;
}

CommandResult install_package(const std::string& source, const std::string& name, bool gui_pkexec) {
    if (!is_valid_identifier(name)) {
        return { -1, "Invalid package identifier: " + name };
    }
    if (source == "apt") {
        return run_privileged({"apt-get", "install", "-y", name}, gui_pkexec);
    }
    if (source == "snap") {
        return run_privileged({"snap", "install", name}, gui_pkexec);
    }
    if (source == "flatpak") {
        return run_argv({"flatpak", "install", "-y", name});
    }
    return { -1, "Unsupported install source: " + source + " (use apt, snap, or flatpak)" };
}

CommandResult uninstall_package(const std::string& source, const std::string& name, bool gui_pkexec) {
    if (!is_valid_identifier(name)) {
        return { -1, "Invalid package identifier: " + name };
    }
    if (source == "apt") {
        return run_privileged({"apt-get", "remove", "-y", name}, gui_pkexec);
    }
    if (source == "snap") {
        return run_privileged({"snap", "remove", name}, gui_pkexec);
    }
    if (source == "flatpak") {
        return run_argv({"flatpak", "uninstall", "-y", name});
    }
    if (source == "local-bin") {
        std::string user_bin = home_dir() + "/.local/bin/" + name;
        std::error_code ec;
        if (fs::exists(user_bin, ec)) {
            if (fs::remove(user_bin, ec)) {
                return { 0, "Removed " + user_bin };
            }
            return { -1, "Failed to remove " + user_bin + ": " + ec.message() };
        }
        std::string sys_bin = "/usr/local/bin/" + name;
        if (fs::exists(sys_bin, ec)) {
            return run_privileged({"rm", "-f", sys_bin}, gui_pkexec);
        }
        return { -1, "Local binary not found: " + name };
    }
    return { -1, "Unsupported uninstall source: " + source };
}

CommandResult update_package(const std::string& source, const std::string& name, bool gui_pkexec) {
    if (!is_valid_identifier(name)) {
        return { -1, "Invalid package identifier: " + name };
    }
    if (source == "apt") {
        return run_privileged({"apt-get", "install", "--only-upgrade", "-y", name}, gui_pkexec);
    }
    if (source == "snap") {
        return run_privileged({"snap", "refresh", name}, gui_pkexec);
    }
    if (source == "flatpak") {
        return run_argv({"flatpak", "update", "-y", name});
    }
    return { -1, "Update not supported for source: " + source };
}

CommandResult update_all_packages(bool gui_pkexec) {
    std::string combined;
    int final_rc = 0;
    if (command_exists("apt-get")) {
        auto r1 = run_privileged({"sh", "-c", "apt-get update && apt-get upgrade -y"}, gui_pkexec);
        combined += "[APT]\n" + r1.output + "\n";
        if (r1.exit_code != 0) final_rc = r1.exit_code;
    }
    if (command_exists("snap")) {
        auto r2 = run_privileged({"snap", "refresh"}, gui_pkexec);
        combined += "[SNAP]\n" + r2.output + "\n";
        if (r2.exit_code != 0 && final_rc == 0) final_rc = r2.exit_code;
    }
    if (command_exists("flatpak")) {
        auto r3 = run_argv({"flatpak", "update", "-y"});
        combined += "[FLATPAK]\n" + r3.output + "\n";
        if (r3.exit_code != 0 && final_rc == 0) final_rc = r3.exit_code;
    }
    return { final_rc, combined };
}

} // namespace syspulse
