# Contributing to SysPulse

Thank you for considering contributing to **SysPulse**!

## Development Setup

1. Fork the repository and create a feature branch from `main`:
   ```bash
   git checkout -b feat/your-feature-name
   ```
2. Install build dependencies (Ubuntu / Debian):
   ```bash
   sudo apt-get install -y build-essential cmake pkg-config \
     libsqlite3-dev libssl-dev libgtk-3-dev \
     libayatana-appindicator3-dev libwebkit2gtk-4.1-dev
   ```
3. Build and run unit tests:
   ```bash
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j"$(nproc)"
   ctest --test-dir build --output-on-failure
   ```

## Guidelines

- Follow C++20 standards with zero compiler warnings (`-Wall -Wextra -Wpedantic`).
- Never introduce shell command interpolation for user-supplied package or service names — always use `is_valid_identifier()` and `run_argv()` / `run_privileged()`.
- Keep UI components modular under `assets/ui/components/` and avoid external CDN dependencies.
- All pull requests must target a feature branch and pass CI checks before merging into protected `main`.
