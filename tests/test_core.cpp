#include "syspulse/common.hpp"
#include "syspulse/db.hpp"
#include "syspulse/metrics.hpp"
#include "syspulse/packages.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

int main() {
    // 1. Identifier validation (prevents command injection)
    assert(syspulse::is_valid_identifier("vim"));
    assert(syspulse::is_valid_identifier("postgresql@18-main.service"));
    assert(!syspulse::is_valid_identifier("vim; rm -rf /"));
    assert(!syspulse::is_valid_identifier("-rf"));
    assert(!syspulse::is_valid_identifier("pkg$(whoami)"));

    // 2. Formatting & JSON escaping helpers
    assert(syspulse::format_kb(1024ULL * 1024ULL) == "1.00 GB");
    assert(syspulse::json_escape("a\"b\\c\nd") == "a\\\"b\\\\c\\nd");

    // 3. Duplicate package normalization
    assert(syspulse::normalize_package_key("antigravity-ide") == "antigravity");
    assert(syspulse::normalize_package_key("antigravity-ide-snap") == "antigravity");
    assert(syspulse::normalize_package_key("core22") == "snap-core-base");
    assert(syspulse::normalize_package_key("core24") == "snap-core-base");
    assert(syspulse::normalize_package_key("org.gnome.Calculator") == "calculator");

    // 4. Live /proc metrics check
    auto m = syspulse::collect_metrics(nullptr, 5);
    assert(m.ram_total_kb > 0);
    assert(m.ram_used_kb > 0);
    assert(m.cpu_cores >= 1);
    assert(!m.top_processes.empty());

    // 5. Database auth (register, wrong login, valid login, logout) & usage tracking
    std::string tmp_db = (fs::temp_directory_path() / "syspulse_unit_test.db").string();
    std::error_code ec;
    fs::remove(tmp_db, ec);

    {
        syspulse::Database db(tmp_db);
        assert(db.is_open());

        std::string err;
        assert(db.register_user("testuser", "secret123", "test@example.com", "developer", err));
        auto u = db.current_user();
        assert(u.has_value());
        assert(u->username == "testuser");
        assert(u->role == "developer");

        assert(db.logout_user());
        assert(!db.current_user().has_value());

        assert(!db.login_user("testuser", "wrongpass", err));
        assert(db.login_user("testuser", "secret123", err));
        assert(db.current_user().has_value());

        assert(db.record_app_sighting("htop", "proc", 1.5, 4096, syspulse::now_epoch()));
        auto map = db.load_app_usage();
        assert(map.count("htop") == 1);
        assert(map["htop"].peak_rss_kb == 4096);

        assert(db.add_notification("warning", "CRASH", "Test Alert", "Crash alert stored"));
        assert(db.unread_notification_count() == 1);
        auto notifs = db.list_notifications(10);
        assert(notifs.size() == 1 && notifs[0].title == "Test Alert");
        assert(db.mark_notifications_read());
        assert(db.unread_notification_count() == 0);
        assert(db.clear_notifications());
        assert(db.list_notifications(10).empty());
    }

    fs::remove(tmp_db, ec);

    // 6. Separated log file append / read / clear
    std::string tmp_log = (fs::temp_directory_path() / "syspulse_unit_test.log").string();
    fs::remove(tmp_log, ec);
    assert(syspulse::append_log_file(tmp_log, "INFO", "unit test entry"));
    std::string tail = syspulse::read_log_tail(tmp_log, 10);
    assert(tail.find("unit test entry") != std::string::npos);
    assert(syspulse::clear_log_file(tmp_log));
    assert(syspulse::read_log_tail(tmp_log, 10).empty());
    fs::remove(tmp_log, ec);

    std::cout << "All SysPulse core unit tests passed!\n";
    return 0;
}
