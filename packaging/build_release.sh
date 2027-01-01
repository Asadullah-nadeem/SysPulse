#!/usr/bin/env bash
set -euo pipefail

VERSION="${1:-1.0.0}"
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$PROJECT_DIR/build"
DIST_DIR="$PROJECT_DIR/dist"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
UNAME_ARCH="$(uname -m)"

echo "==> Building SysPulse v${VERSION} (Release)..."
cmake -S "$PROJECT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" -j"$(nproc)"

echo "==> Running unit tests..."
ctest --test-dir "$BUILD_DIR" --output-on-failure

rm -rf "$DIST_DIR"
mkdir -p "$DIST_DIR"

# ------------------------------------------------------------------
# 1. Portable Tarball Release: SysPulse-v<ver>-linux-<arch>.tar.gz
# ------------------------------------------------------------------
TAR_NAME="SysPulse-v${VERSION}-linux-${UNAME_ARCH}"
TAR_STAGE="$DIST_DIR/$TAR_NAME"
mkdir -p "$TAR_STAGE/bin" "$TAR_STAGE/share/syspulse/ui/components" "$TAR_STAGE/share/syspulse/ui/styles" "$TAR_STAGE/share/syspulse/icons"

install -m 0755 "$BUILD_DIR/syspulse" "$TAR_STAGE/bin/syspulse"
install -m 0755 "$BUILD_DIR/syspulsed" "$TAR_STAGE/bin/syspulsed"
install -m 0755 "$BUILD_DIR/syspulse-bar" "$TAR_STAGE/bin/syspulse-bar"
cat > "$TAR_STAGE/bin/syspulse-gui" <<'EOF'
#!/usr/bin/env bash
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "$SCRIPT_DIR/syspulse-bar" --open "$@"
EOF
chmod 0755 "$TAR_STAGE/bin/syspulse-gui"

install -m 0644 "$PROJECT_DIR/assets/ui/index.html" "$TAR_STAGE/share/syspulse/ui/index.html"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.min.css" "$TAR_STAGE/share/syspulse/ui/bootstrap.min.css"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.bundle.min.js" "$TAR_STAGE/share/syspulse/ui/bootstrap.bundle.min.js"
install -m 0644 "$PROJECT_DIR/assets/ui/styles/theme.css" "$TAR_STAGE/share/syspulse/ui/styles/theme.css"
for f in "$PROJECT_DIR"/assets/ui/components/*.js; do
    install -m 0644 "$f" "$TAR_STAGE/share/syspulse/ui/components/$(basename "$f")"
done
for f in "$PROJECT_DIR"/assets/icons/*.png; do
    install -m 0644 "$f" "$TAR_STAGE/share/syspulse/icons/$(basename "$f")"
done

install -m 0644 "$PROJECT_DIR/README.md" "$TAR_STAGE/README.md"
install -m 0644 "$PROJECT_DIR/LICENSE" "$TAR_STAGE/LICENSE"
install -m 0644 "$PROJECT_DIR/CHANGELOG.md" "$TAR_STAGE/CHANGELOG.md"

cat > "$TAR_STAGE/install-release.sh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
PKG_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="$HOME/.local/bin"
SHARE_DIR="$HOME/.local/share/syspulse"
APP_DIR="$HOME/.local/share/applications"

mkdir -p "$BIN_DIR" "$SHARE_DIR/ui/components" "$SHARE_DIR/ui/styles" "$SHARE_DIR/icons" \
         "$HOME/.local/share/icons/hicolor/256x256/apps" "$HOME/.local/share/icons/hicolor/64x64/apps" \
         "$HOME/.local/share/icons/hicolor/48x48/apps" "$HOME/.local/share/icons/hicolor/24x24/apps" \
         "$APP_DIR" "$HOME/.config/autostart" "$HOME/.config/systemd/user" \
         "$HOME/.config/environment.d" "$HOME/.local/state/syspulse/logs"
chmod 700 "$SHARE_DIR" "$HOME/.local/state/syspulse" "$HOME/.local/state/syspulse/logs"

install -m 0755 "$PKG_DIR/bin/syspulse" "$BIN_DIR/syspulse"
install -m 0755 "$PKG_DIR/bin/syspulsed" "$BIN_DIR/syspulsed"
install -m 0755 "$PKG_DIR/bin/syspulse-bar" "$BIN_DIR/syspulse-bar"
cat > "$BIN_DIR/syspulse-gui" <<EOW
#!/usr/bin/env bash
exec "$BIN_DIR/syspulse-bar" --open "\$@"
EOW
chmod 0755 "$BIN_DIR/syspulse-gui"

cp -r "$PKG_DIR/share/syspulse/ui/"* "$SHARE_DIR/ui/"
cp -r "$PKG_DIR/share/syspulse/icons/"* "$SHARE_DIR/icons/"
install -m 0644 "$SHARE_DIR/icons/syspulse-256.png" "$HOME/.local/share/icons/hicolor/256x256/apps/syspulse.png"
install -m 0644 "$SHARE_DIR/icons/syspulse-64.png" "$HOME/.local/share/icons/hicolor/64x64/apps/syspulse.png"
install -m 0644 "$SHARE_DIR/icons/syspulse-48.png" "$HOME/.local/share/icons/hicolor/48x48/apps/syspulse.png"
install -m 0644 "$SHARE_DIR/icons/syspulse-24.png" "$HOME/.local/share/icons/hicolor/24x24/apps/syspulse.png"

cat > "$HOME/.config/environment.d/syspulse.conf" <<EOC
PATH=$HOME/.local/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:/snap/bin
EOC

cat > "$HOME/.config/systemd/user/syspulsed.service" <<EOS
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
EOS

cat > "$HOME/.config/autostart/syspulse-bar.desktop" <<EOA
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
EOA

cat > "$APP_DIR/syspulse.desktop" <<EOD
[Desktop Entry]
Type=Application
Name=SysPulse Optimizer
Comment=Linux System Health, Duplicate Software & Service Manager
Exec=$BIN_DIR/syspulse-bar --open
Icon=syspulse
StartupWMClass=syspulse-bar
Terminal=false
Categories=System;Settings;Monitor;
EOD

systemctl --user daemon-reload >/dev/null 2>&1 || true
systemctl --user enable --now syspulsed.service >/dev/null 2>&1 || true
echo "SysPulse installed! Run 'syspulse status' or 'syspulse gui'."
EOF
chmod 0755 "$TAR_STAGE/install-release.sh"

tar -C "$DIST_DIR" -czf "$DIST_DIR/${TAR_NAME}.tar.gz" "$TAR_NAME"
rm -rf "$TAR_STAGE"

# ------------------------------------------------------------------
# 2. Debian / Ubuntu Package: syspulse_<ver>_<arch>.deb
# ------------------------------------------------------------------
DEB_NAME="syspulse_${VERSION}_${ARCH}"
DEB_STAGE="$DIST_DIR/$DEB_NAME"
mkdir -p "$DEB_STAGE/DEBIAN" \
         "$DEB_STAGE/usr/bin" \
         "$DEB_STAGE/usr/share/syspulse/ui/components" \
         "$DEB_STAGE/usr/share/syspulse/ui/styles" \
         "$DEB_STAGE/usr/share/syspulse/icons" \
         "$DEB_STAGE/usr/share/applications" \
         "$DEB_STAGE/etc/xdg/autostart" \
         "$DEB_STAGE/usr/lib/systemd/user" \
         "$DEB_STAGE/usr/share/icons/hicolor/256x256/apps" \
         "$DEB_STAGE/usr/share/icons/hicolor/64x64/apps" \
         "$DEB_STAGE/usr/share/icons/hicolor/48x48/apps" \
         "$DEB_STAGE/usr/share/icons/hicolor/24x24/apps"

install -m 0755 "$BUILD_DIR/syspulse" "$DEB_STAGE/usr/bin/syspulse"
install -m 0755 "$BUILD_DIR/syspulsed" "$DEB_STAGE/usr/bin/syspulsed"
install -m 0755 "$BUILD_DIR/syspulse-bar" "$DEB_STAGE/usr/bin/syspulse-bar"
cat > "$DEB_STAGE/usr/bin/syspulse-gui" <<'EOF'
#!/usr/bin/env bash
exec /usr/bin/syspulse-bar --open "$@"
EOF
chmod 0755 "$DEB_STAGE/usr/bin/syspulse-gui"

install -m 0644 "$PROJECT_DIR/assets/ui/index.html" "$DEB_STAGE/usr/share/syspulse/ui/index.html"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.min.css" "$DEB_STAGE/usr/share/syspulse/ui/bootstrap.min.css"
install -m 0644 "$PROJECT_DIR/assets/ui/bootstrap.bundle.min.js" "$DEB_STAGE/usr/share/syspulse/ui/bootstrap.bundle.min.js"
install -m 0644 "$PROJECT_DIR/assets/ui/styles/theme.css" "$DEB_STAGE/usr/share/syspulse/ui/styles/theme.css"
for f in "$PROJECT_DIR"/assets/ui/components/*.js; do
    install -m 0644 "$f" "$DEB_STAGE/usr/share/syspulse/ui/components/$(basename "$f")"
done
for f in "$PROJECT_DIR"/assets/icons/*.png; do
    install -m 0644 "$f" "$DEB_STAGE/usr/share/syspulse/icons/$(basename "$f")"
done
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-256.png" "$DEB_STAGE/usr/share/icons/hicolor/256x256/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-64.png" "$DEB_STAGE/usr/share/icons/hicolor/64x64/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-48.png" "$DEB_STAGE/usr/share/icons/hicolor/48x48/apps/syspulse.png"
install -m 0644 "$PROJECT_DIR/assets/icons/syspulse-24.png" "$DEB_STAGE/usr/share/icons/hicolor/24x24/apps/syspulse.png"

cat > "$DEB_STAGE/usr/lib/systemd/user/syspulsed.service" <<'EOF'
[Unit]
Description=SysPulse Background Usage & Telemetry Daemon
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/syspulsed
Restart=on-failure
RestartSec=5

[Install]
WantedBy=default.target
EOF

cat > "$DEB_STAGE/etc/xdg/autostart/syspulse-bar.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=SysPulse Top Bar Monitor
Comment=Live RAM and CPU Monitor
Exec=/usr/bin/syspulse-bar
Icon=syspulse
StartupWMClass=syspulse-bar
Terminal=false
Categories=System;Monitor;
X-GNOME-Autostart-enabled=true
EOF

cat > "$DEB_STAGE/usr/share/applications/syspulse.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=SysPulse Optimizer
Comment=Linux System Health, Duplicate Software & Service Manager
Exec=/usr/bin/syspulse-bar --open
Icon=syspulse
StartupWMClass=syspulse-bar
Terminal=false
Categories=System;Settings;Monitor;
EOF

cat > "$DEB_STAGE/DEBIAN/control" <<EOF
Package: syspulse
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Depends: libsqlite3-0, libssl3t64 | libssl3, libgtk-3-0, libayatana-appindicator3-1, libwebkit2gtk-4.1-0
Maintainer: Asadullah Nadeem <opensource@syspulse.local>
Description: Linux System Optimizer, Duplicate Software Auditor & Live Top Bar Monitor
 SysPulse is a native C++20 Linux utility providing both a GTK3/WebKitGTK GUI
 with a system Top Bar monitor and a global CLI for auditing installed,
 duplicate, and unused packages, managing systemd services, startup apps,
 cron jobs, storage cleanup, and system crash notifications.
EOF

cat > "$DEB_STAGE/DEBIAN/postinst" <<'EOF'
#!/usr/bin/env bash
set -e
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
EOF
chmod 0755 "$DEB_STAGE/DEBIAN/postinst"

dpkg-deb --build --root-owner-group "$DEB_STAGE" "$DIST_DIR/${DEB_NAME}.deb"
rm -rf "$DEB_STAGE"

# ------------------------------------------------------------------
# 3. Checksums
# ------------------------------------------------------------------
(cd "$DIST_DIR" && sha256sum "${TAR_NAME}.tar.gz" "${DEB_NAME}.deb" > SHA256SUMS.txt)

echo "==> Release artifacts created in $DIST_DIR:"
ls -lh "$DIST_DIR"
cat "$DIST_DIR/SHA256SUMS.txt"
