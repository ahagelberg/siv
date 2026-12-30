#!/bin/sh
# Installs siv into $PREFIX (default ~/.local): the binary, a desktop entry, an icon,
# and registers it as the default handler for the image/document types it supports.
# Run with --uninstall to remove them again.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
prefix=${PREFIX:-"$HOME/.local"}
bin_dir="$prefix/bin"
apps_dir="$prefix/share/applications"
icons_dir="$prefix/share/icons/hicolor/scalable/apps"
mimes_file="$root/packaging/mime-types.txt"

refresh_desktop_database() {
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database -q "$apps_dir" 2>/dev/null || true
    fi
}

if [ "${1:-}" = "--uninstall" ]; then
    rm -f "$bin_dir/siv" "$apps_dir/siv.desktop" "$icons_dir/siv.svg"
    refresh_desktop_database
    echo "==> removed siv from $prefix"
    exit 0
fi

binary=${BINARY:-"$root/siv"}
if [ ! -f "$binary" ]; then
    echo "build first: blood build -o siv" >&2
    exit 1
fi

install -Dm755 "$binary" "$bin_dir/siv"
install -d "$apps_dir" "$icons_dir"
mime_list=$(tr '\n' ';' < "$mimes_file")
sed -e "s|@EXEC@|$bin_dir/siv|g" -e "s|@MIME_TYPES@|$mime_list|g" "$root/packaging/siv.desktop.in" > "$apps_dir/siv.desktop"
cp -f "$root/packaging/siv.svg" "$icons_dir/siv.svg"
refresh_desktop_database

if command -v xdg-mime >/dev/null 2>&1; then
    while IFS= read -r mime; do
        if [ -n "$mime" ]; then xdg-mime default siv.desktop "$mime" || true; fi
    done < "$mimes_file"
fi
echo "==> installed siv into $prefix; default handler for $(grep -c . "$mimes_file") types"
