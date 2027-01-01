# SysPulse

> **A lightweight, native C++20 Linux system optimizer, duplicate/unused software auditor, background service controller, and live Top Bar + Desktop monitor.**

![Language](https://img.shields.io/badge/C%2B%2B-20-0f766e)
![Platform](https://img.shields.io/badge/Platform-Linux-1e293b)
![License](https://img.shields.io/badge/License-MIT-15803d)

---

## Why I Built SysPulse

Modern Linux workstations often accumulate dozens of unused packages, duplicate installations across ecosystems (`apt`, `snap`, `flatpak`, and local binaries), and heavyweight background daemons (databases, containers, remote agents, print/discovery services) running continuously at boot. Even on 16 GB or 32 GB machines, silent background contention and swap pressure lead to avoidable lag.

I built **SysPulse** as a fast, zero-bloat, open-source Linux utility written in **C++20** to give complete visibility and one-click control over what is installed, what is duplicated, what is unused, and what is running in the background — available in both a **clean GUI Dashboard + Top Bar widget** and a **global CLI**.

---

## Key Features

### 1. Live System Health, Graph & Top Bar Widget
- **Top Bar Indicator (`syspulse-bar`):** Docks directly into your Linux Top Bar (`AppIndicator3`) and autoboots on login, displaying real-time **RAM** and **CPU** usage with the custom SysPulse icon.
- **Live CPU & RAM Graph:** Real-time rolling SVG chart tracking CPU and memory utilization every 2 seconds.
- **Complete System Records:** Inspect OS, kernel, architecture, root disk usage, load averages, uptime, package ecosystem counts, active services, and SQLite telemetry history.
- **Overlap / Contention Engine:** Automatically detects memory saturation, swap activity, and competing heavy background daemons.

### 2. Software Audit & Duplicate ("Double-Installed") Detector
- Scans installed software across **APT** (`apt-mark showmanual` + `dpkg-query`), **Snap**, **Flatpak**, and standalone user/local executables (`~/.local/bin`, `/usr/local/bin`).
- Normalizes package identities across ecosystems to flag **duplicate installations** (for example, the same tool installed via both `apt` and `snap` or local binary).
- Cross-references live `/proc` process sightings recorded by the lightweight `syspulsed` background daemon (`systemd --user`) to identify **unused/dormant software** and reclaimable disk space.
- Install, update, or uninstall packages directly from the GUI or CLI with PolicyKit (`pkexec`) / `sudo` authorization.

### 3. Background Service Optimizer
- Lists running `systemd` (system & user) services with actual memory usage and impact categorization (`heavy-dev`, `optional-bg`, `essential`, `other`).
- Stop or disable unneeded startup services in one click (with safety confirmations for essential desktop units).

### 4. Startup Apps, Cron Jobs & Storage Cleanup
- **Startup Apps:** Inspect and toggle login autostart `.desktop` entries (`~/.config/autostart` & `/etc/xdg/autostart`).
- **Cron Jobs:** View system cron schedules and create, pause, or delete user `crontab` tasks directly from the GUI or CLI.
- **Storage & Cleanup:** Audit user cache, desktop trash, APT archives, and systemd journal usage with safe one-click cleanup.

### 5. Notifications Center & Manual-Only Settings
- **Notifications Page:** Centralized alert viewer (`Select All`, `Mark All Read`, `Copy All`, `Clear All`, and per-item Copy) backed by SQLite + native Top-Right toasts and desktop notifications (`notify-send`).
- **Settings:** Enforces manual-only software updates, zero automatic repository pulls, configurable idle thresholds, and optional crash-popup routing.
- **Activity Logs:** Dedicated log directory (`$XDG_STATE_HOME/syspulse/logs/`) separating action/audit logs (`syspulse-actions.log`) from daemon telemetry logs (`syspulsed.log`).

### 6. Dual Mode: GUI + Global CLI
- Launch the GUI anytime via `syspulse gui` (single-instance socket raises the existing window without duplicating tray icons).
- Run every audit, package operation, or service action from any terminal with the global `syspulse` command.

---

## Architecture

```text
SysPulse/
├── assets/
│   ├── icons/                  # Custom SysPulse application icons (PNG multi-size)
│   └── ui/                     # Offline Bootstrap 5.3.3 UI & modular components
│       ├── components/         # Reusable Button, Icon, Sidebar, StatCard, Toast
│       ├── styles/             # Calm soft-neutral Roboto stylesheet
│       └── index.html
├── include/syspulse/           # C++20 headers (common, db, metrics, packages, services)
├── src/
│   ├── common.cpp              # XDG paths, structured logging, safe process execution
│   ├── db.cpp                  # SQLite3 persistence & OpenSSL PBKDF2 auth helpers
│   ├── metrics.cpp             # Native /proc, uname, and statvfs telemetry reader
│   ├── packages.cpp            # APT/Snap/Flatpak/local-bin scanner & package actions
│   ├── services.cpp            # systemd unit scanner & service controller
│   ├── cli_main.cpp            # `syspulse` global CLI binary
│   ├── daemon_main.cpp         # `syspulsed` lightweight usage-tracking daemon
│   └── ui_main.cpp             # `syspulse-bar` AppIndicator + WebKitGTK desktop UI
├── tests/                      # CTest unit test suite
├── .github/                    # CI workflow, issue templates, PR template
├── packaging/                  # Release packager (.deb, .tar.gz, SHA256SUMS)
├── install.sh / uninstall.sh   # Automated global PATH, systemd & autostart setup
├── CHANGELOG.md                # Release changelog
├── LICENSE                     # MIT License
├── THIRD_PARTY_LICENSES.md     # Bundled & linked open-source licenses
├── SECURITY.md                 # Security design & vulnerability policy
└── CONTRIBUTING.md             # Contribution guidelines
```

---

## Quick Start

### Option A: Install Prebuilt Release Package (Recommended)
Download the latest `.deb` or `.tar.gz` archive from the [GitHub Releases](https://github.com/Asadullah-nadeem/SysPulse/releases) page:

```bash
# Ubuntu / Debian (.deb)
sudo apt install ./syspulse_1.0.0_amd64.deb

# Portable Tarball (.tar.gz)
tar -xzf SysPulse-v1.0.0-linux-x86_64.tar.gz
cd SysPulse-v1.0.0-linux-x86_64
./install-release.sh
```

### Option B: Build from Source

#### Prerequisites (Ubuntu / Debian)
```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake pkg-config \
  libsqlite3-dev libssl-dev libgtk-3-dev \
  libayatana-appindicator3-dev libwebkit2gtk-4.1-dev
```

#### Clone, Build & Install Globally
```bash
git clone https://github.com/Asadullah-nadeem/SysPulse.git
cd SysPulse
./install.sh
```

What `install.sh` sets up automatically:
- Compiles Release C++20 binaries and runs `ctest` unit tests.
- Installs `syspulse`, `syspulse-gui`, `syspulse-bar`, and `syspulsed` into `$HOME/.local/bin` and exports it on your global `PATH` (use `sudo ./install.sh --system` for `/usr/local/bin`).
- Enables `syspulsed.service` (`systemd --user`) for continuous lightweight usage tracking.
- Registers `$HOME/.config/autostart/syspulse-bar.desktop` and the desktop launcher icon so SysPulse starts automatically after reboot/login.

---

## Usage

### GUI Mode
```bash
syspulse gui            # Open or focus the GUI Dashboard
syspulse --gui          # Alias for GUI mode
syspulse-gui            # Direct GUI launcher
```

### CLI Mode
```bash
# Live system health, RAM/CPU, overlap score, and top processes
syspulse status

# Audit installed, duplicate, and unused software
syspulse scan
syspulse duplicates
syspulse unused --days 14
syspulse list --source snap

# Install, update, or remove packages
syspulse install apt <package>
syspulse uninstall snap <package>
syspulse update all

# Inspect & optimize running background services
syspulse services
syspulse service stop-disable <unit>

# View separated action or daemon logs
syspulse logs
syspulse logs --daemon

# License & version
syspulse license
syspulse --version
```

### Uninstall
```bash
./uninstall.sh
```

---

## Security & Open-Source Governance

- **Security Policy:** See [SECURITY.md](SECURITY.md) for strict input allowlisting, `execvp`/`pkexec` isolation, `0700`/`0600` file permissions, and local-only WebKitGTK navigation rules.
- **Contributing:** Contributions, bug reports, and pull requests are welcome! See [CONTRIBUTING.md](CONTRIBUTING.md) and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).
- **License:** Distributed under the **MIT License** ([LICENSE](LICENSE) & [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)).
