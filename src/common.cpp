#include "syspulse/common.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <pwd.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace syspulse {

std::string home_dir() {
    const char* h = std::getenv("HOME");
    if (h && *h) return std::string(h);
    if (struct passwd* pw = getpwuid(getuid())) {
        if (pw->pw_dir && *pw->pw_dir) return std::string(pw->pw_dir);
    }
    return "/tmp";
}

std::string data_dir() {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.local/share");
    std::string dir = base + "/syspulse";
    ensure_dir(dir);
    chmod(dir.c_str(), 0700);
    return dir;
}

std::string config_dir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.config");
    std::string dir = base + "/syspulse";
    ensure_dir(dir);
    chmod(dir.c_str(), 0700);
    return dir;
}

std::string log_dir() {
    const char* xdg = std::getenv("XDG_STATE_HOME");
    std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.local/state");
    std::string dir = base + "/syspulse/logs";
    ensure_dir(dir);
    chmod((base + "/syspulse").c_str(), 0700);
    chmod(dir.c_str(), 0700);
    return dir;
}

std::string action_log_path() {
    return log_dir() + "/syspulse-actions.log";
}

std::string daemon_log_path() {
    return log_dir() + "/syspulsed.log";
}

std::string db_path() {
    return data_dir() + "/syspulse.db";
}

std::string ui_assets_dir() {
    std::error_code ec;
    // 1. Relative to executable (e.g. ../share/syspulse/ui or ../assets/ui)
    std::string exe = fs::read_symlink("/proc/self/exe", ec).string();
    if (!exe.empty()) {
        fs::path bin_dir = fs::path(exe).parent_path();
        for (const auto& rel : { bin_dir / "../share/syspulse/ui", bin_dir / "../assets/ui" }) {
            fs::path p = fs::weakly_canonical(rel, ec);
            if (!ec && fs::exists(p / "index.html", ec)) return p.string();
        }
    }
    // 2. XDG / user / system data directories
    std::vector<std::string> candidates = {
        data_dir() + "/ui",
        "/usr/local/share/syspulse/ui",
        "/usr/share/syspulse/ui"
    };
    for (const auto& c : candidates) {
        if (fs::exists(c + "/index.html", ec)) return c;
    }
    return data_dir() + "/ui";
}

std::string app_icon_path() {
    std::error_code ec;
    std::string exe = fs::read_symlink("/proc/self/exe", ec).string();
    if (!exe.empty()) {
        fs::path bin_dir = fs::path(exe).parent_path();
        for (const auto& rel : {
                bin_dir / "../share/syspulse/icons/syspulse.png",
                bin_dir / "../assets/icons/syspulse.png" }) {
            fs::path p = fs::weakly_canonical(rel, ec);
            if (!ec && fs::exists(p, ec)) return p.string();
        }
    }
    std::vector<std::string> candidates = {
        data_dir() + "/icons/syspulse.png",
        home_dir() + "/.local/share/icons/hicolor/256x256/apps/syspulse.png",
        "/usr/local/share/syspulse/icons/syspulse.png",
        "/usr/share/icons/hicolor/256x256/apps/syspulse.png"
    };
    for (const auto& c : candidates) {
        if (fs::exists(c, ec)) return c;
    }
    return "";
}

bool ensure_dir(const std::string& path) {
    std::error_code ec;
    if (fs::exists(path, ec)) return fs::is_directory(path, ec);
    return fs::create_directories(path, ec);
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string to_lower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string json_escape(const std::string& s) {
    std::ostringstream oss;
    for (unsigned char c : s) {
        switch (c) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    oss << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
                } else {
                    oss << static_cast<char>(c);
                }
        }
    }
    return oss.str();
}

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> lines;
    std::istringstream iss(s);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> parts;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) parts.push_back(tok);
    return parts;
}

std::string join(const std::vector<std::string>& items, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

std::string format_kb(uint64_t kb) {
    return format_bytes(kb * 1024ULL);
}

std::string format_bytes(uint64_t bytes) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    const double b = static_cast<double>(bytes);
    if (b >= 1024.0 * 1024.0 * 1024.0) {
        oss << (b / (1024.0 * 1024.0 * 1024.0)) << " GB";
    } else if (b >= 1024.0 * 1024.0) {
        oss << (b / (1024.0 * 1024.0)) << " MB";
    } else if (b >= 1024.0) {
        oss << (b / 1024.0) << " KB";
    } else {
        oss << bytes << " B";
    }
    return oss.str();
}

std::string format_age_days(int64_t epoch_sec, int64_t now_sec) {
    if (epoch_sec <= 0) return "never";
    int64_t diff = now_sec - epoch_sec;
    if (diff < 60) return "just now";
    if (diff < 3600) return std::to_string(diff / 60) + "m ago";
    if (diff < 86400) return std::to_string(diff / 3600) + "h ago";
    return std::to_string(diff / 86400) + "d ago";
}

bool is_valid_identifier(const std::string& name) {
    if (name.empty() || name.size() > 160) return false;
    if (name[0] == '-') return false;
    for (unsigned char c : name) {
        bool ok = std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '+' || c == '@' || c == ':';
        if (!ok) return false;
    }
    return true;
}

bool command_exists(const std::string& bin) {
    if (!is_valid_identifier(bin)) return false;
    std::string cmd = "command -v " + bin + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}

CommandResult run_shell(const std::string& cmd) {
    CommandResult res;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        res.exit_code = -1;
        res.output = "Failed to spawn shell command";
        return res;
    }
    std::array<char, 4096> buf{};
    while (fgets(buf.data(), static_cast<int>(buf.size()), pipe) != nullptr) {
        res.output.append(buf.data());
    }
    int status = pclose(pipe);
    if (WIFEXITED(status)) res.exit_code = WEXITSTATUS(status);
    else res.exit_code = status;
    return res;
}

CommandResult run_argv(const std::vector<std::string>& args) {
    CommandResult res;
    if (args.empty()) {
        res.exit_code = -1;
        res.output = "Empty argument list";
        return res;
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        res.exit_code = -1;
        res.output = "Failed to create pipe";
        return res;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        res.exit_code = -1;
        res.output = "Fork failed";
        return res;
    }

    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);

        std::vector<char*> c_args;
        c_args.reserve(args.size() + 1);
        for (const auto& a : args) c_args.push_back(const_cast<char*>(a.c_str()));
        c_args.push_back(nullptr);

        execvp(c_args[0], c_args.data());
        _exit(127);
    }

    close(pipefd[1]);
    std::array<char, 4096> buf{};
    ssize_t n = 0;
    while ((n = read(pipefd[0], buf.data(), buf.size())) > 0) {
        res.output.append(buf.data(), static_cast<size_t>(n));
    }
    close(pipefd[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) res.exit_code = WEXITSTATUS(status);
    else res.exit_code = status;
    return res;
}

CommandResult run_privileged(const std::vector<std::string>& args, bool prefer_gui_pkexec) {
    if (geteuid() == 0) {
        return run_argv(args);
    }
    std::vector<std::string> full;
    if (prefer_gui_pkexec && command_exists("pkexec")) {
        full.push_back("pkexec");
    } else if (command_exists("sudo")) {
        full.push_back("sudo");
    } else if (command_exists("pkexec")) {
        full.push_back("pkexec");
    }
    full.insert(full.end(), args.begin(), args.end());
    return run_argv(full);
}

int64_t now_epoch() {
    return static_cast<int64_t>(std::time(nullptr));
}

bool append_log_file(const std::string& path, const std::string& level, const std::string& message) {
    return append_structured_log(path, level, "SYSTEM", "syspulse", message);
}

bool append_structured_log(const std::string& path,
                           const std::string& level,
                           const std::string& category,
                           const std::string& source,
                           const std::string& message) {
    std::ofstream ofs(path, std::ios::app);
    if (!ofs.is_open()) return false;
    chmod(path.c_str(), 0600);

    std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
    localtime_r(&t, &tm_buf);
    char ts[32]{};
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_buf);

    std::string lvl = level;
    if (lvl.size() < 5) lvl.append(5 - lvl.size(), ' ');
    std::string cat = category;
    if (cat.size() < 9) cat.append(9 - cat.size(), ' ');

    ofs << ts << " | " << lvl << " | " << cat << " | " << source << " | " << message << "\n";
    return ofs.good();
}

std::string read_log_tail(const std::string& path, size_t max_lines) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return "";
    std::deque<std::string> lines;
    std::string line;
    while (std::getline(ifs, line)) {
        lines.push_back(line);
        if (lines.size() > max_lines) lines.pop_front();
    }
    std::ostringstream oss;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) oss << "\n";
        oss << lines[i];
    }
    return oss.str();
}

bool clear_log_file(const std::string& path) {
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return false;
    chmod(path.c_str(), 0600);
    return true;
}

} // namespace syspulse
