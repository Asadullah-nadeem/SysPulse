#include "syspulse/db.hpp"
#include "syspulse/common.hpp"

#include <iomanip>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sqlite3.h>
#include <sstream>
#include <sys/stat.h>
#include <vector>

namespace syspulse {

namespace {

std::string to_hex(const unsigned char* data, size_t len) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (size_t i = 0; i < len; ++i) {
        oss << std::setw(2) << static_cast<int>(data[i]);
    }
    return oss.str();
}

std::vector<unsigned char> from_hex(const std::string& hex) {
    std::vector<unsigned char> out;
    if (hex.size() % 2 != 0) return out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        unsigned int byte = 0;
        std::istringstream iss(hex.substr(i, 2));
        iss >> std::hex >> byte;
        out.push_back(static_cast<unsigned char>(byte));
    }
    return out;
}

std::string random_hex(size_t bytes) {
    std::vector<unsigned char> buf(bytes);
    if (RAND_bytes(buf.data(), static_cast<int>(bytes)) != 1) {
        return "";
    }
    return to_hex(buf.data(), buf.size());
}

std::string pbkdf2_hash(const std::string& password, const std::vector<unsigned char>& salt) {
    unsigned char out[32];
    if (PKCS5_PBKDF2_HMAC(password.c_str(),
                          static_cast<int>(password.size()),
                          salt.data(),
                          static_cast<int>(salt.size()),
                          100000,
                          EVP_sha256(),
                          sizeof(out),
                          out) != 1) {
        return "";
    }
    return to_hex(out, sizeof(out));
}

} // namespace

Database::Database(const std::string& path) {
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
        last_error_ = db_ ? sqlite3_errmsg(db_) : "sqlite3_open failed";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return;
    }
    chmod(path.c_str(), 0600);
    sqlite3_busy_timeout(db_, 3000);
    exec_sql("PRAGMA journal_mode=WAL;");
    exec_sql("PRAGMA foreign_keys=ON;");
    init_schema();
}

Database::~Database() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::exec_sql(const std::string& sql) {
    char* errmsg = nullptr;
    int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        last_error_ = errmsg ? errmsg : "SQL execution failed";
        if (errmsg) sqlite3_free(errmsg);
        return false;
    }
    return true;
}

bool Database::init_schema() {
    const char* schema = R"SQL(
        CREATE TABLE IF NOT EXISTS users (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT UNIQUE NOT NULL,
            email TEXT NOT NULL DEFAULT '',
            role TEXT NOT NULL DEFAULT 'developer',
            password_hash TEXT NOT NULL,
            salt TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS sessions (
            token TEXT PRIMARY KEY,
            user_id INTEGER NOT NULL,
            created_at INTEGER NOT NULL,
            expires_at INTEGER NOT NULL,
            active INTEGER NOT NULL DEFAULT 1,
            FOREIGN KEY(user_id) REFERENCES users(id) ON DELETE CASCADE
        );
        CREATE TABLE IF NOT EXISTS app_usage (
            name TEXT PRIMARY KEY,
            source TEXT NOT NULL DEFAULT 'proc',
            exec_count INTEGER NOT NULL DEFAULT 0,
            total_cpu_sec REAL NOT NULL DEFAULT 0.0,
            peak_rss_kb INTEGER NOT NULL DEFAULT 0,
            last_seen INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS telemetry_history (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            ts INTEGER NOT NULL,
            cpu_pct REAL NOT NULL,
            ram_used_kb INTEGER NOT NULL,
            ram_total_kb INTEGER NOT NULL,
            swap_used_kb INTEGER NOT NULL,
            overlap_score INTEGER NOT NULL,
            alert_summary TEXT NOT NULL DEFAULT ''
        );
        CREATE TABLE IF NOT EXISTS preferences (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS notifications (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            ts INTEGER NOT NULL,
            level TEXT NOT NULL,
            category TEXT NOT NULL,
            title TEXT NOT NULL,
            message TEXT NOT NULL,
            read INTEGER NOT NULL DEFAULT 0
        );
    )SQL";
    return exec_sql(schema);
}

bool Database::register_user(const std::string& username,
                             const std::string& password,
                             const std::string& email,
                             const std::string& role,
                             std::string& error_out) {
    if (!db_) {
        error_out = "Database not open";
        return false;
    }
    std::string clean_user = trim(username);
    if (clean_user.size() < 3 || !is_valid_identifier(clean_user)) {
        error_out = "Username must be at least 3 valid characters (alphanumeric/._-)";
        return false;
    }
    if (password.size() < 4) {
        error_out = "Password must be at least 4 characters";
        return false;
    }

    std::string salt_hex = random_hex(16);
    if (salt_hex.empty()) {
        error_out = "Failed to generate cryptographic salt";
        return false;
    }
    auto salt_bytes = from_hex(salt_hex);
    std::string hash_hex = pbkdf2_hash(password, salt_bytes);
    if (hash_hex.empty()) {
        error_out = "Password hashing failed";
        return false;
    }

    const char* sql = "INSERT INTO users(username, email, role, password_hash, salt, created_at) VALUES(?,?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        error_out = sqlite3_errmsg(db_);
        return false;
    }

    std::string clean_role = trim(role).empty() ? "developer" : trim(role);
    int64_t now = now_epoch();
    sqlite3_bind_text(stmt, 1, clean_user.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, trim(email).c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, clean_role.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, hash_hex.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, salt_hex.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, now);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        error_out = (rc == SQLITE_CONSTRAINT) ? "Username already exists" : sqlite3_errmsg(db_);
        return false;
    }

    return login_user(clean_user, password, error_out);
}

bool Database::login_user(const std::string& username,
                          const std::string& password,
                          std::string& error_out) {
    if (!db_) {
        error_out = "Database not open";
        return false;
    }
    std::string clean_user = trim(username);
    const char* sql = "SELECT id, password_hash, salt FROM users WHERE username = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        error_out = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(stmt, 1, clean_user.c_str(), -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        error_out = "Invalid username or password";
        return false;
    }

    int64_t user_id = sqlite3_column_int64(stmt, 0);
    std::string stored_hash = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    std::string salt_hex = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    sqlite3_finalize(stmt);

    auto salt_bytes = from_hex(salt_hex);
    std::string computed_hash = pbkdf2_hash(password, salt_bytes);
    if (computed_hash.empty() ||
        computed_hash.size() != stored_hash.size() ||
        CRYPTO_memcmp(computed_hash.data(), stored_hash.data(), stored_hash.size()) != 0) {
        error_out = "Invalid username or password";
        return false;
    }

    exec_sql("UPDATE sessions SET active = 0 WHERE active = 1;");

    std::string token = random_hex(24);
    if (token.empty()) {
        error_out = "Failed to generate session token";
        return false;
    }
    int64_t now = now_epoch();
    int64_t expires = now + 30LL * 86400LL;

    const char* ins = "INSERT INTO sessions(token, user_id, created_at, expires_at, active) VALUES(?,?,?,?,1);";
    sqlite3_stmt* s2 = nullptr;
    if (sqlite3_prepare_v2(db_, ins, -1, &s2, nullptr) != SQLITE_OK) {
        error_out = sqlite3_errmsg(db_);
        return false;
    }
    sqlite3_bind_text(s2, 1, token.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s2, 2, user_id);
    sqlite3_bind_int64(s2, 3, now);
    sqlite3_bind_int64(s2, 4, expires);
    rc = sqlite3_step(s2);
    sqlite3_finalize(s2);
    if (rc != SQLITE_DONE) {
        error_out = sqlite3_errmsg(db_);
        return false;
    }

    return set_pref("active_session_token", token);
}

bool Database::logout_user() {
    if (!db_) return false;
    exec_sql("UPDATE sessions SET active = 0 WHERE active = 1;");
    exec_sql("DELETE FROM preferences WHERE key = 'active_session_token';");
    return true;
}

std::optional<UserProfile> Database::current_user() {
    if (!db_) return std::nullopt;
    auto tok = get_pref("active_session_token");
    if (!tok.has_value() || tok->empty()) return std::nullopt;

    const char* sql = R"SQL(
        SELECT u.id, u.username, u.email, u.role, u.created_at
        FROM sessions s
        JOIN users u ON u.id = s.user_id
        WHERE s.token = ? AND s.active = 1 AND s.expires_at > ?
        LIMIT 1;
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(stmt, 1, tok->c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, now_epoch());

    std::optional<UserProfile> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        UserProfile u;
        u.id = sqlite3_column_int64(stmt, 0);
        u.username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        u.email = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        u.role = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        u.created_at = sqlite3_column_int64(stmt, 4);
        out = std::move(u);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool Database::has_any_user() {
    if (!db_) return false;
    const char* sql = "SELECT COUNT(*) FROM users;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    bool any = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        any = sqlite3_column_int64(stmt, 0) > 0;
    }
    sqlite3_finalize(stmt);
    return any;
}

bool Database::record_app_sighting(const std::string& name,
                                   const std::string& source,
                                   double cpu_sec_delta,
                                   uint64_t rss_kb,
                                   int64_t seen_ts) {
    if (!db_ || name.empty()) return false;
    const char* sql = R"SQL(
        INSERT INTO app_usage(name, source, exec_count, total_cpu_sec, peak_rss_kb, last_seen)
        VALUES(?, ?, 1, ?, ?, ?)
        ON CONFLICT(name) DO UPDATE SET
            exec_count = app_usage.exec_count + 1,
            total_cpu_sec = app_usage.total_cpu_sec + excluded.total_cpu_sec,
            peak_rss_kb = MAX(app_usage.peak_rss_kb, excluded.peak_rss_kb),
            last_seen = MAX(app_usage.last_seen, excluded.last_seen);
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, to_lower(name).c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, source.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 3, cpu_sec_delta);
    sqlite3_bind_int64(stmt, 4, static_cast<int64_t>(rss_kb));
    sqlite3_bind_int64(stmt, 5, seen_ts);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::unordered_map<std::string, AppUsageRecord> Database::load_app_usage() {
    std::unordered_map<std::string, AppUsageRecord> map;
    if (!db_) return map;
    const char* sql = "SELECT name, source, exec_count, total_cpu_sec, peak_rss_kb, last_seen FROM app_usage;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return map;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        AppUsageRecord r;
        r.name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        r.source = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        r.exec_count = sqlite3_column_int64(stmt, 2);
        r.total_cpu_sec = sqlite3_column_double(stmt, 3);
        r.peak_rss_kb = static_cast<uint64_t>(sqlite3_column_int64(stmt, 4));
        r.last_seen = sqlite3_column_int64(stmt, 5);
        map[r.name] = r;
    }
    sqlite3_finalize(stmt);
    return map;
}

bool Database::record_telemetry(const TelemetrySample& sample) {
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT INTO telemetry_history(ts, cpu_pct, ram_used_kb, ram_total_kb, swap_used_kb, overlap_score, alert_summary)
        VALUES(?,?,?,?,?,?,?);
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, sample.ts);
    sqlite3_bind_double(stmt, 2, sample.cpu_pct);
    sqlite3_bind_int64(stmt, 3, static_cast<int64_t>(sample.ram_used_kb));
    sqlite3_bind_int64(stmt, 4, static_cast<int64_t>(sample.ram_total_kb));
    sqlite3_bind_int64(stmt, 5, static_cast<int64_t>(sample.swap_used_kb));
    sqlite3_bind_int(stmt, 6, sample.overlap_score);
    sqlite3_bind_text(stmt, 7, sample.alert_summary.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    // Keep last 7 days only
    int64_t cutoff = sample.ts - 7LL * 86400LL;
    sqlite3_stmt* del = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM telemetry_history WHERE ts < ?;", -1, &del, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(del, 1, cutoff);
        sqlite3_step(del);
        sqlite3_finalize(del);
    }
    return rc == SQLITE_DONE;
}

std::vector<TelemetrySample> Database::recent_telemetry(int limit) {
    std::vector<TelemetrySample> out;
    if (!db_) return out;
    const char* sql = R"SQL(
        SELECT ts, cpu_pct, ram_used_kb, ram_total_kb, swap_used_kb, overlap_score, alert_summary
        FROM telemetry_history ORDER BY id DESC LIMIT ?;
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        TelemetrySample s;
        s.ts = sqlite3_column_int64(stmt, 0);
        s.cpu_pct = sqlite3_column_double(stmt, 1);
        s.ram_used_kb = static_cast<uint64_t>(sqlite3_column_int64(stmt, 2));
        s.ram_total_kb = static_cast<uint64_t>(sqlite3_column_int64(stmt, 3));
        s.swap_used_kb = static_cast<uint64_t>(sqlite3_column_int64(stmt, 4));
        s.overlap_score = sqlite3_column_int(stmt, 5);
        s.alert_summary = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        out.push_back(std::move(s));
    }
    sqlite3_finalize(stmt);
    return out;
}

bool Database::set_pref(const std::string& key, const std::string& value) {
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT INTO preferences(key, value) VALUES(?, ?)
        ON CONFLICT(key) DO UPDATE SET value = excluded.value;
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::optional<std::string> Database::get_pref(const std::string& key) {
    if (!db_) return std::nullopt;
    const char* sql = "SELECT value FROM preferences WHERE key = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    std::optional<std::string> val;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    }
    sqlite3_finalize(stmt);
    return val;
}

bool Database::add_notification(const std::string& level,
                                const std::string& category,
                                const std::string& title,
                                const std::string& message) {
    if (!db_) return false;
    const char* sql = "INSERT INTO notifications(ts, level, category, title, message, read) VALUES(?,?,?,?,?,0);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, now_epoch());
    sqlite3_bind_text(stmt, 2, level.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, message.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    // Retain latest 150 notifications
    exec_sql("DELETE FROM notifications WHERE id NOT IN (SELECT id FROM notifications ORDER BY id DESC LIMIT 150);");
    return rc == SQLITE_DONE;
}

std::vector<SystemNotification> Database::list_notifications(int limit) {
    std::vector<SystemNotification> out;
    if (!db_) return out;
    const char* sql = "SELECT id, ts, level, category, title, message, read FROM notifications ORDER BY id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(stmt, 1, limit);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SystemNotification n;
        n.id = sqlite3_column_int64(stmt, 0);
        n.ts = sqlite3_column_int64(stmt, 1);
        n.level = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        n.category = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        n.title = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        n.message = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        n.read = sqlite3_column_int(stmt, 6) != 0;
        out.push_back(std::move(n));
    }
    sqlite3_finalize(stmt);
    return out;
}

bool Database::mark_notifications_read() {
    if (!db_) return false;
    return exec_sql("UPDATE notifications SET read = 1 WHERE read = 0;");
}

bool Database::clear_notifications() {
    if (!db_) return false;
    return exec_sql("DELETE FROM notifications;");
}

int Database::unread_notification_count() {
    if (!db_) return 0;
    const char* sql = "SELECT COUNT(*) FROM notifications WHERE read = 0;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    int cnt = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) cnt = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return cnt;
}

} // namespace syspulse
