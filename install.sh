#!/usr/bin/env bash
# bSuite installer for Linux and macOS
#
#   curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash
#   curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash -s -- --uninstall
#
# Options: see usage() below.
# Everything runs from main() at the end, so an interrupted download does nothing.
set -euo pipefail

REPO=Berry-OS/bSuite
APPS="b3D bCad bDesign bEpub bIllust bPdf bPhoto bPre bSheet bWord"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m[!]\033[0m %s\n' "$*" >&2; }
die() { printf '\033[1;31m[x]\033[0m %s\n' "$*" >&2; exit 1; }
lower() { printf '%s' "$1" | tr '[:upper:]' '[:lower:]'; }

usage() {
  cat <<'USAGE'
bSuite installer
  --version TAG   release to install (default: latest)
  --prefix DIR    default: ~/.local, or /usr/local as root
  --app-dir DIR   macOS: folder for the apps (default: ~/Applications, or /Applications as root)
  --uninstall     remove bSuite; documents stay
USAGE
}

# Prints "URL SHA256" of the asset whose name ends in $1. The API answers one field per line.
find_asset() {
  awk -F'"' -v end="$1" '
    $2 == "name" { digest = "" }
    $2 == "digest" { digest = $4 }
    $2 == "browser_download_url" && !found && substr($4, length($4) - length(end) + 1) == end {
      sub(/^sha256:/, "", digest); print $4, digest; found = 1 }'
}

sha256() {
  if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | awk '{print $1}'
}

refresh_databases() {
  if command -v update-mime-database >/dev/null; then update-mime-database "$PREFIX/share/mime" >/dev/null 2>&1 || true; fi
  if command -v update-desktop-database >/dev/null; then update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true; fi
}

# Nautilus, Nemo, Caja and Thunar only offer the files of this folder. Empty when it is not set up.
user_templates() {
  local dir
  [ "$(id -u)" -ne 0 ] && command -v xdg-user-dir >/dev/null || return 0
  dir=$(xdg-user-dir TEMPLATES)
  if [ -d "$dir" ] && [ "${dir%/}" != "${HOME%/}" ]; then printf '%s\n' "${dir%/}"; fi
}

# "Create new" of the file manager: PCManFM and Dolphin read share/templates, the others the folder above.
# (No .desktop links: PCManFM would copy the link itself.)
install_templates() {
  local file dir
  dir=$(user_templates)
  mkdir -p "$PREFIX/share/templates"
  for file in "$LIB"/share/templates/*; do
    [ -f "$file" ] || continue
    cp "$file" "$PREFIX/share/templates/"
    command -v nautilus >/dev/null || command -v nemo >/dev/null || command -v caja >/dev/null || command -v thunar >/dev/null || continue
    if [ -n "$dir" ] && [ ! -e "$dir/${file##*/}" ]; then cp "$file" "$dir/"; fi
  done
}

remove_templates() {  # a template that was changed stays
  local file dir
  for file in "$LIB"/share/templates/*; do
    for dir in "$PREFIX/share/templates" "$(user_templates)"; do
      if [ -n "$dir" ] && cmp -s "$file" "$dir/${file##*/}"; then rm -f "$dir/${file##*/}"; fi
    done
  done
}

is_ours() {  # a link into our folder, or a script marked by install_macos
  if [ -L "$1" ]; then
    case $(readlink "$1") in "$LIB"/*) return 0 ;; esac
    return 1
  fi
  [ -f "$1" ] && grep -q '^# bSuite launcher$' "$1" 2>/dev/null
}

command_files() {
  local app
  for app in bsuite $APPS; do
    printf '%s\n' "$PREFIX/bin/$app"
    [ "$app" = bsuite ] || printf '%s\n' "$PREFIX/bin/$(lower "$app")"
  done
}

remove_commands() {
  local file
  command_files | while IFS= read -r file; do
    if is_ours "$file"; then rm -f "${file:?}"; fi
  done
}

install_linux() {
  local source=$1 app file problem
  if ! problem=$("$source/bsuite" --list 2>&1 >/dev/null); then
    printf '%s\n' "$problem" >&2
    case $problem in
      *libGL.so*) die "OpenGL is missing. Install libgl1 (Debian, Ubuntu) or libglvnd-glx (Fedora) and try again." ;;
      *libglfw.so*) die "This release needs GLFW 3. Install libglfw3 (Debian, Ubuntu) or glfw (Fedora) and try again." ;;
      *GLIBC_*) die "This release needs a newer Linux distribution." ;;
      *) die "bSuite does not run on this computer." ;;
    esac
  fi
  file=$(command_files | while IFS= read -r file; do
    if { [ -e "$file" ] || [ -L "$file" ]; } && ! is_ours "$file"; then printf '%s ' "$file"; fi
  done)
  [ -z "$file" ] || die "Another program already uses this name: ${file% }. Use another --prefix."
  mkdir -p "$PREFIX/bin" "$PREFIX/lib"
  rm -rf "${LIB:?}.new"
  cp -R "$source" "$LIB.new"
  rm -rf "${LIB:?}"
  mv "$LIB.new" "$LIB"
  command_files | while IFS= read -r file; do ln -sfn "$LIB/bsuite" "$file"; done
  if [ -d "$LIB/share" ]; then
    mkdir -p "$PREFIX/share/applications" "$PREFIX/share/mime/packages"
    for file in "$LIB"/share/*.desktop; do
      # Menus do not always see ~/.local/bin in PATH.
      awk -v bin="$PREFIX/bin/" '/^Exec=/ { split(substr($0, 6), a, " "); print "Exec=\"" bin a[1] "\" %f"; next } { print }' \
        "$file" >"$PREFIX/share/applications/${file##*/}"
    done
    cp "$LIB/share/bsuite.xml" "$PREFIX/share/mime/packages/"
    install_templates
    refresh_databases
  fi
}

install_macos() {
  local source=$1 app target file
  mkdir -p "$PREFIX/bin" "$APP_DIR"
  for app in $APPS; do
    target=$APP_DIR/$app.app
    rm -rf "${target:?}.new"
    cp -R "$source/$app.app" "$target.new"
    rm -rf "${target:?}"
    mv "$target.new" "$target"
    file=$PREFIX/bin/$(lower "$app")
    if { [ -e "$file" ] || [ -L "$file" ]; } && ! is_ours "$file"; then
      warn "$file belongs to another program; left as it is"
      continue
    fi
    # A link would hide the bundle, and with it the fonts, from the app.
    printf '#!/bin/sh\n# bSuite launcher\nfor f in "%s"/Contents/MacOS/*; do exec "$f" "$@"; done\n' "$target" >"$file"
    chmod 755 "$file"
  done
}

uninstall() {
  local app
  remove_commands
  if [ "$OS" = macos ]; then
    for app in $APPS; do rm -rf "${APP_DIR:?}/${app:?}.app"; done
  else
    if [ -f "$LIB/bsuite" ]; then
      for app in $APPS; do rm -f "${PREFIX:?}/share/applications/$(lower "$app").desktop"; done
      rm -f "${PREFIX:?}/share/mime/packages/bsuite.xml"
      remove_templates
      rm -rf "${LIB:?}"
      refresh_databases
    fi
  fi
  log "bSuite was removed"
}

main() {
  local version=latest remove='' suffix release asset url digest source
  PREFIX='' APP_DIR='' TMP=''
  while [ $# -gt 0 ]; do
    case $1 in
      --version|--prefix|--app-dir)
        [ $# -ge 2 ] && [ -n "$2" ] || die "$1 needs a value"
        case $1 in --version) version=$2 ;; --prefix) PREFIX=$2 ;; --app-dir) APP_DIR=$2 ;; esac
        shift 2 ;;
      --uninstall) remove=1; shift ;;
      -h|--help) usage; exit 0 ;;
      *) die "Unknown option: $1" ;;
    esac
  done
  if [ "$(id -u)" -eq 0 ]; then
    PREFIX=${PREFIX:-/usr/local} APP_DIR=${APP_DIR:-/Applications}
  else
    PREFIX=${PREFIX:-$HOME/.local} APP_DIR=${APP_DIR:-$HOME/Applications}
  fi
  case $PREFIX$APP_DIR in *[\"\$\`\\%]*) die "These folder names are not supported" ;; esac
  case $PREFIX in /*) ;; *) PREFIX=$PWD/$PREFIX ;; esac
  case $APP_DIR in /*) ;; *) APP_DIR=$PWD/$APP_DIR ;; esac
  LIB=$PREFIX/lib/bsuite

  case $(uname -s) in
    Linux) OS=linux suffix=-linux-$(uname -m).tar.gz ;;
    Darwin) OS=macos suffix=-macos.tar.gz ;;
    *) die "Only Linux and macOS are supported. Windows: https://github.com/$REPO/releases" ;;
  esac
  if [ -n "$remove" ]; then uninstall; return; fi

  [ "$version" = latest ] || version=tags/$version
  release=$(curl -fsSL "https://api.github.com/repos/$REPO/releases/$version") || die "The release was not found. See https://github.com/$REPO/releases"
  asset=$(printf '%s\n' "$release" | find_asset "$suffix")
  [ -n "$asset" ] || die "This release has no package for $(uname -s) $(uname -m). See https://github.com/$REPO/releases"
  url=${asset%% *} digest=${asset#* }
  [ -n "$digest" ] || die "GitHub gave no checksum for this file"

  TMP=$(mktemp -d "${TMPDIR:-/tmp}/bsuite-install.XXXXXX")
  trap 'rm -rf "${TMP:?}"' EXIT
  log "Downloading ${url##*/}"
  curl -fL --progress-bar --retry 3 -o "$TMP/package.tar.gz" "$url"
  [ "$(sha256 "$TMP/package.tar.gz")" = "$digest" ] || die "The checksum does not match. Try again."
  mkdir "$TMP/files"
  tar -xzf "$TMP/package.tar.gz" -C "$TMP/files"
  source=$(echo "$TMP"/files/*)
  [ -d "$source" ] || die "The package has an unexpected layout"
  "install_$OS" "$source"

  if [ "$OS" = macos ]; then log "Installed 8 apps in $APP_DIR"; else log "Installed bSuite in $LIB"; fi
  log "Commands in $PREFIX/bin: b3d bcad bdesign bepub billust bpdf bphoto bpre bsheet bword"
  case :$PATH: in
    *:"$PREFIX/bin":*) ;;
    *) warn "$PREFIX/bin is not in PATH. Add this to your shell profile: export PATH=\"$PREFIX/bin:\$PATH\"" ;;
  esac
}

main "$@"
