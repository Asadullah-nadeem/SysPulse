# Changelog

All notable changes to **SysPulse** are documented in this file.

## [1.0.0] - 2027-01-01

### Added
- **Dual Mode (GUI + Global CLI):**
  - `syspulse` global CLI (`status`, `scan`, `list`, `duplicates`, `unused`, `services`, `service`, `cron`, `startup`, `storage`, `install`, `uninstall`, `update`, `logs`, `gui`, `license`).
  - `syspulse-bar` native GTK3 + Ayatana AppIndicator3 Top Bar monitor + WebKitGTK Bootstrap 5 desktop dashboard (single-instance Unix socket IPC).
  - `syspulsed` lightweight `systemd --user` background daemon recording `/proc` process sightings and telemetry history into SQLite.
- **Live Health & Visual Telemetry:**
  - Cardless Live Health view with KPI cards, 2-second rolling SVG CPU & RAM utilization graph, full OS/kernel/disk/package/service records, resource gauges, overlap contention detector, and top memory processes.
  - Compact fixed-width Top Bar indicator (`RAM` & `CPU`) and dropdown menu with live bar meters and Top 3 memory consumers.
- **Software, Startup, Cron & Storage Management:**
  - Multi-ecosystem package audit across APT, Snap, Flatpak, and local executables with duplicate ("double-installed") and unused software detection.
  - Background `systemd` service optimizer, XDG autostart Startup Apps manager, user/system Cron Jobs manager, and Storage & Cache cleanup auditor.
- **Notifications Center & Manual-Only Settings:**
  - Dedicated Sidebar **Notifications** page with `Select All`, `Mark All Read`, `Copy All`, `Clear All`, and per-item Copy buttons backed by native GTK clipboard.
  - Top-Right toast notifications & desktop alerts (`notify-send`) with persistent SQLite history and `/var/crash` monitoring.
  - **Settings** page enforcing manual-only software updates, disabled automatic pulls/rescans, and optional OS crash-popup routing.
- **Packaging & Security:**
  - Automated `install.sh` / `uninstall.sh` with automatic user profile and global `PATH` setup (`~/.config/environment.d/syspulse.conf`).
  - Release packaging script (`packaging/build_release.sh`) producing `.deb`, `.tar.gz`, and `SHA256SUMS.txt`.
