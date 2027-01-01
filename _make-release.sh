#!/usr/bin/env bash
# _make-release.sh — bSuite の配布物をまとめて作る
#
#   ./_make-release.sh                 # このコンピューター用 + Windows + macOS + HTML
#   ./_make-release.sh --windows       # Windows x86_64 (.zip)。Linux では MinGW-w64 でクロスビルド
#   ./_make-release.sh --macos         # macOS ユニバーサル (.tar.gz)。Linux では clang + lld でクロスビルド
#   ./_make-release.sh --linux         # Linux (.tar.gz)。Linux のみ
#   ./_make-release.sh --html          # bSuite.html + fonts/ (.zip)
#   複数を同時に指定できます。成果物は dist/ に置きます。
#
# 環境変数:
#   VERSION      成果物の日付 (既定: 今日、YYYYMMDD)
#   JOBS         並列数
#   WINDOWS_CC   Windows 用コンパイラー (既定: x86_64-w64-mingw32-gcc)
#   MAC_ARCHS    macOS のアーキテクチャー (既定: "arm64 x86_64")
#   SDKROOT      macOS SDK。省略時は自動取得して ~/.cache/bsuite/macos に保存
#   LINUX_GLIBC  Linux 版が動く最も古い glibc (既定: 2.28)
if [ -z "${BASH_VERSION:-}" ]; then exec bash "$0" "$@"; fi
set -euo pipefail
cd "$(dirname "$0")"

info() { printf '\033[0;36m[INFO]\033[0m %s\n' "$*"; }
success() { printf '\033[0;32m[OK]\033[0m %s\n' "$*"; }
die() { printf '\033[0;31m[ERROR]\033[0m %s\n' "$*" >&2; exit 1; }

HOST=$(uname -s)
TARGETS=()
while (( $# )); do
  case $1 in
    --windows|--macos|--linux|--html) TARGETS+=("${1#--}") ;;
    -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
    *) die "不明なオプション: $1" ;;
  esac
  shift
done
if (( ! ${#TARGETS[@]} )); then
  TARGETS=(windows macos html)
  [[ $HOST != Linux ]] || TARGETS=(linux "${TARGETS[@]}")
fi

read -ra APPS < <(sed -n 's/^APPS := //p' Makefile)
VERSION=${VERSION:-$(TZ=Asia/Tokyo date +%Y%m%d)}
JOBS=${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}
WINDOWS_CC=${WINDOWS_CC:-x86_64-w64-mingw32-gcc}
MAC_MIN=11.0
OUT=$PWD/dist
LOGS=$PWD/build/release
mkdir -p "$OUT" "$LOGS"
MAKE_ARGS=(-j"$JOBS")
[[ -s luna-ui/luna-ui.h ]] || die "luna-ui がありません。git submodule update --init --recursive を実行してください。"

# Pack on the temporary file system: the source tree may be on exFAT, which has no file modes.
STAGE=$(mktemp -d "${TMPDIR:-/tmp}/bsuite-release.XXXXXX")
trap 'rm -rf "$STAGE"' EXIT

need() {
  command -v "$1" >/dev/null || die "$1 が見つかりません。$2"
}
build() {  # build NAME make-arguments...
  local log="$LOGS/$1.log"
  shift
  info "ビルド中 (ログ: $log)"
  make "${MAKE_ARGS[@]}" "$@" >"$log" 2>&1 && return
  grep -nE -m5 'error:|undefined (reference|symbol)|\*\*\*|No such file' "$log" >&2 || tail -n 20 "$log" >&2
  die "ビルドに失敗しました: $log"
}
notices() {  # notices DIRECTORY
  cp luna-ui/LICENSE "$1/LICENSE.txt"
  cat platform/FONTS.txt bDesign/data/LICENSE.txt >"$1/FONTS.txt"
}
pack() {  # pack NAME zip|tar.gz
  local file="$OUT/$1.$2"
  find "$STAGE/$1" -type d -exec chmod 755 {} +
  rm -f "$file"
  if [[ $2 == zip ]]; then
    (cd "$STAGE" && zip -qr -X "$file" "$1")
  else
    COPYFILE_DISABLE=1 tar -C "$STAGE" -czf "$file" "$1"
  fi
  success "$file"
}

make_linux() {
  local name="bsuite-$VERSION-linux-$(uname -m)" app
  [[ $HOST == Linux ]] || die "--linux は Linux でのみ作れます"
  source platform/linux/setup-portable.sh
  build linux "${LINUX_ARGS[@]}" multicall
  mkdir -p "$STAGE/$name/fonts" "$STAGE/$name/share"
  install -m 755 build/portable/bsuite "$STAGE/$name/"
  install -m 644 "$linux_dir/GLFW-LICENSE.md" platform/linux/*.desktop platform/linux/bsuite.xml "$STAGE/$name/share/"
  install -m 644 -D -t "$STAGE/$name/share/templates" platform/linux/templates/*
  for app in "${APPS[@]}"; do ln -s bsuite "$STAGE/$name/$app"; done
  install -m 644 luna-ui/fonts/{LunaSymbols-*.otf,Inter-Regular.ttf} "$STAGE/$name/fonts/"
  cp -r bDesign/data "$STAGE/$name/"
  notices "$STAGE/$name"
  pack "$name" tar.gz
}

make_windows() {
  local name="bsuite-$VERSION-windows-x86_64" app low exe
  need "${WINDOWS_CC%% *}" "sudo dnf install mingw64-gcc (または apt-get install gcc-mingw-w64-x86-64) を実行してください。"
  need zip "zip をインストールしてください。"
  build windows windows "WINDOWS_CC=$WINDOWS_CC" "WINCC=$WINDOWS_CC" "WIN_CC=$WINDOWS_CC"
  mkdir -p "$STAGE/$name/fonts"
  for app in "${APPS[@]}"; do
    low=$(tr '[:upper:]' '[:lower:]' <<<"$app")
    exe=$app/build/windows/$low.exe
    [[ $app != bPdf ]] || exe=$app/build/win/$low.exe
    install -m 755 "$exe" "$STAGE/$name/$app.exe"
  done
  install -m 644 luna-ui/fonts/{LunaSymbols-*.otf,Inter-Regular.ttf} "$STAGE/$name/fonts/"
  cp -r bDesign/data "$STAGE/$name/"
  notices "$STAGE/$name"
  pack "$name" zip
}

make_macos() {
  local name="bsuite-$VERSION-macos" app bundle plist arch
  local args=(macos)
  if [[ $HOST == Linux ]]; then
    source platform/macos/setup-cross.sh
    args+=(OS=Darwin UNAME=Darwin)
    # bPdf uses the same object files for Linux and macOS.
    rm -f bPdf/build/{core.o,bpdf-cli,form-test}
    trap 'rm -f bPdf/build/{core.o,bpdf-cli}' EXIT
  fi
  build macos "${args[@]}" "ARCHS=${MAC_ARCHS:-arm64 x86_64}"
  mkdir -p "$STAGE/$name"
  for app in "${APPS[@]}"; do
    bundle=$app/build/macos/$app.app
    [[ $app != bPdf ]] || bundle=$app/build/$app.app
    cp -r "$bundle" "$STAGE/$name/"
    bundle=$STAGE/$name/$app.app
    rm -rf "$bundle/Contents/_CodeSignature"
    find "$bundle" -type f -exec chmod 644 {} +
    chmod 755 "$bundle"/Contents/MacOS/*
    if [[ $HOST == Linux ]]; then
      # The compiler targets this version; the Info.plist of the Luna UI example says 10.13.
      sed -i "s|<string>10\.13</string>|<string>$MAC_MIN</string>|" "$bundle/Contents/Info.plist"
      rcodesign sign "$bundle" >>"$LOGS/macos.log" 2>&1 || die "署名に失敗しました: $LOGS/macos.log"
    else
      codesign --force --sign "${SIGN_IDENTITY:--}" "$bundle"
    fi
  done
  notices "$STAGE/$name"
  pack "$name" tar.gz
}

make_html() {
  local name="bsuite-$VERSION-html"
  need zip "zip をインストールしてください。"
  build html html
  mkdir -p "$STAGE/$name"
  cp -r build/web/bSuite.html build/web/fonts "$STAGE/$name/"
  cp luna-ui/LICENSE "$STAGE/$name/LICENSE.txt"
  pack "$name" zip
}

for target in "${TARGETS[@]}"; do
  # A subshell keeps the macOS tools in PATH away from the other targets.
  (trap - EXIT; "make_$target")
done
