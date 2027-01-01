#!/usr/bin/env bash
set -euo pipefail

echo "==> Stopping SysPulse services..."
if command -v systemctl >/dev/null 2>&1; then
    systemctl --user disable --now syspulsed.service >/dev/null 2>&1 || true
fi
pkill -x syspulse-bar >/dev/null 2>&1 || true
pkill -x syspulsed >/dev/null 2>&1 || true

for dir in "$HOME/.local/bin" "/usr/local/bin"; do
    for bin in syspulse syspulsed syspulse-bar syspulse-gui; do
        if [[ -w "$dir" && -e "$dir/$bin" ]]; then
            rm -f "$dir/$bin"
            echo "Removed $dir/$bin"
        fi
    done
done

rm -f "$HOME/.config/systemd/user/syspulsed.service"
rm -f "$HOME/.config/autostart/syspulse-bar.desktop"
rm -f "$HOME/.local/share/applications/syspulse.desktop"
rm -f "$HOME/.local/share/icons/hicolor/256x256/apps/syspulse.png"
rm -rf "$HOME/.local/share/syspulse/ui" "$HOME/.local/share/syspulse/icons"

if command -v systemctl >/dev/null 2>&1; then
    systemctl --user daemon-reload >/dev/null 2>&1 || true
fi

echo "SysPulse uninstalled. (Database preserved in $HOME/.local/share/syspulse/syspulse.db)"
