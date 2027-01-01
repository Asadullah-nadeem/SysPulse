#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$PROJECT_DIR/build"
SYSTEM_INSTALL=false

if [[ "${1:-}" == "--system" ]]; then
    SYSTEM_INSTALL=true
fi

echo "==> Building SysPulse (C++20 Release)..."
cmake -S "$PROJECT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j"$(nproc)"

echo "==> Running Core Unit Tests..."
ctest --test-dir "$BUILD_DIR" --output-on-failure

if [[ "$SYSTEM_INSTALL" == true ]]; then
    BIN_DIR="/usr/local/bin"
    APP_DIR="/usr/share/applications"
    SHARE_DIR="/usr/local/share/syspulse"
else
    BIN_DIR="$HOME/.local/bin"
    APP_DIR="$HOME/.local/share/applications"
    SHARE_DIR="$HOME/.local/share/syspulse"
fi

mkdir -p "$BIN_DIR" "$APP_DIR" "$SHARE_DIR/ui/components" "$SHARE_DIR/ui/styles" "$SHARE_DIR/icons" "$HOME/.local/share/icons/hicolor/256x256/apps" "$HOME/.local/share/icons/hicolor/64x64/apps" "$HOME/.local/share/icons/hicolor/48x48/apps" "$HOME/.local/share/icons/hicolor/24x24/apps" "$HOME/.config/autostart" "$HOME/.config/systemd/user" "$HOME/.local/share/syspulse" "$HOME/.local/state/syspulse/logs"
chmod 700 "$HOME/.local/share/syspulse" "$HOME/.local/state/syspulse" "$HOME/.local/state/syspulse/logs"

echo "==> Installing SysPulse icons & Bootstrap UI assets to $SHARE_DIR..."
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse.png" "$SHARE_DIR/icons/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-256.png" "$HOME/.local/share/icons/hicolor/256x256/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-64.png" "$HOME/.local/share/icons/hicolor/64x64/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-48.png" "$HOME/.local/share/icons/hicolor/48x48/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-24.png" "$HOME/.local/share/icons/hicolor/24x24/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/ui/index.html" "$SHARE_DIR/ui/index.html"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.min.css" "$SHARE_DIR/ui/bootstrap.min.css"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.bundle.min.js" "$SHARE_DIR/ui/bootstrap.bundle.min.js"
install -m 0644 "$PROJECT_DIR/assets/ui/styles/theme.css" "$SHARE_DIR/ui/styles/theme.css"
for comp in "$PROJECT_DIR"/assets/ui/components/*.js; do
    install -m 0644 "$comp" "$SHARE_DIR/ui/components/$(basename "$comp")"
done

echo "==> Installing binaries to $BIN_DIR..."
install -m 0755 "$BUILD_DIR/syspulse" "$BIN_DIR/syspulse"
install -m 0755 "$BUILD_DIR/syspulsed" "$BIN_DIR/syspulsed"
install -m 0755 "$BUILD_DIR/syspulse-bar" "$BIN_DIR/syspulse-bar"
cat > "$BIN_DIR/syspulse-gui" <<EOF
#!/usr/bin/env bash
exec "$BIN_DIR/syspulse-bar" --open "\$@"
EOF
chmod 0755 "$BIN_DIR/syspulse-gui"

if [[ "$SYSTEM_INSTALL" == false ]]; then
    PATH_LINE='export PATH="$HOME/.local/bin:$PATH"'
    for rc in "$HOME/.profile" "$HOME/.bashrc"; do
        if [[ -f "$rc" ]] && ! grep -qF '$HOME/.local/bin' "$rc"; then
            echo "" >> "$rc"
            echo "# Added by SysPulse installer" >> "$rc"
            echo "$PATH_LINE" >> "$rc"
        fi
    done
    if [[ -f "$HOME/.zshrc" ]] && ! grep -qF '$HOME/.local/bin' "$HOME/.zshrc"; then
        echo "" >> "$HOME/.zshrc"
        echo "# Added by SysPulse installer" >> "$HOME/.zshrc"
        echo "$PATH_LINE" >> "$HOME/.zshrc"
    fi
    mkdir -p "$HOME/.config/environment.d"
    cat > "$HOME/.config/environment.d/syspulse.conf" <<EOF
PATH=$HOME/.local/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/snap/bin
EOF
fi

echo "==> Installing systemd user daemon (syspulsed.service)..."
cat > "$HOME/.config/systemd/user/syspulsed.service" <<EOF
[Unit]
Description=SysPulse Background Usage & Telemetry Daemon
After=default.target

[Service]
Type=simple
ExecStart=$BIN_DIR/syspulsed
Restart=on-failure
RestartSec=5

[Install]
WantedBy=default.target
EOF

echo "==> Installing Top Bar autostart & Desktop Launcher..."
cat > "$HOME/.config/autostart/syspulse-bar.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=SysPulse Top Bar Monitor
Comment=Live RAM and CPU Monitor
Exec=$BIN_DIR/syspulse-bar
Icon=syspulse
StartupWMClass=syspulse-bar
Terminal=false
Categories=System;Monitor;
X-GNOME-Autostart-enabled=true
EOF

cat > "$APP_DIR/syspulse.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=SysPulse Optimizer
Comment=Linux System Health, Duplicate Software & Service Manager
Exec=$BIN_DIR/syspulse-bar --open
Icon=syspulse
StartupWMClass=syspulse-bar
Terminal=false
Categories=System;Settings;Monitor;
EOF

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$APP_DIR" >/dev/null 2>&1 || true
fi

if command -v systemctl >/dev/null 2>&1; then
    systemctl --user daemon-reload || true
    systemctl --user enable --now syspulsed.service || true
fi

if [[ -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ]]; then
    pkill -x syspulse-bar >/dev/null 2>&1 || true
    sleep 0.2
    setsid "$BIN_DIR/syspulse-bar" --open </dev/null >/dev/null 2>&1 &
    echo "==> Started syspulse-bar in Top Bar and opened GUI Dashboard."
fi

echo ""
echo "SysPulse installed successfully!"
echo "  CLI binary      : $BIN_DIR/syspulse"
echo "  Daemon service  : syspulsed.service (systemd --user)"
echo "  Top Bar widget  : $HOME/.config/autostart/syspulse-bar.desktop"
echo "Run 'syspulse status' or 'syspulse ui' to begin."
