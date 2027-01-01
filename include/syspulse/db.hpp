#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace syspulse {

struct UserProfile {
    int64_t id = 0;
    std::string username;
    std::string email;
    std::string role;
    int64_t created_at = 0;
};

struct AppUsageRecord {
    std::string name;
    std::string source;
    int64_t exec_count = 0;
    double total_cpu_sec = 0.0;
    uint64_t peak_rss_kb = 0;
    int64_t last_seen = 0;
};

struct TelemetrySample {
    int64_t ts = 0;
    double cpu_pct = 0.0;
    uint64_t ram_used_kb = 0;
    uint64_t ram_total_kb = 0;
    uint64_t swap_used_kb = 0;
    int overlap_score = 0;
    std::string alert_summary;
};

struct SystemNotification {
    int64_t id = 0;
    int64_t ts = 0;
    std::string level;    // "error", "warning", "info", "success"
    std::string category; // "CRASH", "WEBKIT", "OVERLAP", "PACKAGE", "SERVICE", "SYSTEM"
    std::string title;
    std::string message;
    bool read = false;
};

class Database {
public:
    explicit Database(const std::string& path);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool is_open() const { return db_ != nullptr; }
    std::string last_error() const { return last_error_; }

    bool register_user(const std::string& username,
                       const std::string& password,
                       const std::string& email,
                       const std::string& role,
                       std::string& error_out);

    bool login_user(const std::string& username,
                    const std::string& password,
                    std::string& error_out);

    bool logout_user();
    std::optional<UserProfile> current_user();
    bool has_any_user();

    bool record_app_sighting(const std::string& name,
                             const std::string& source,
                             double cpu_sec_delta,
                             uint64_t rss_kb,
                             int64_t seen_ts);

    std::unordered_map<std::string, AppUsageRecord> load_app_usage();

    bool record_telemetry(const TelemetrySample& sample);
    std::vector<TelemetrySample> recent_telemetry(int limit = 60);

    bool set_pref(const std::string& key, const std::string& value);
    std::optional<std::string> get_pref(const std::string& key);

    bool add_notification(const std::string& level,
                          const std::string& category,
                          const std::string& title,
                          const std::string& message);
    std::vector<SystemNotification> list_notifications(int limit = 60);
    bool mark_notifications_read();
    bool clear_notifications();
    int unread_notification_count();

private:
    bool init_schema();
    bool exec_sql(const std::string& sql);

    sqlite3* db_ = nullptr;
    std::string last_error_;
};

} // namespace syspulse
