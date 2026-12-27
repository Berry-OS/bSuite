# Sourced by _make-release.sh on Linux. Puts stand-ins for the tools of
# macOS (xcrun, clang, codesign ...) in front of PATH, so the "macos" targets of the apps work unchanged.
# The compiler and linker are the host's clang and lld. Apple's SDK and rcodesign
# are downloaded once and kept in $MAC_CACHE. SDKROOT uses another SDK.
MAC_CACHE=${MAC_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/bsuite/macos}
MAC_SDK_VERSION=15.5
MAC_SDK_SHA256=c15cf0f3f17d714d1aa5a642da8e118db53d79429eb015771ba816aa7c6c1cbd
RCODESIGN_VERSION=0.29.0
mkdir -p "$MAC_CACHE/bin"

for tool in clang ld64.lld llvm-lipo; do
  command -v "$tool" >/dev/null || die "$tool が見つかりません。sudo dnf install clang lld llvm (または apt-get install clang lld llvm) を実行してください。"
done
# Read the real compiler before the wrapper of the same name comes first in PATH.
mac_clang=$(command -v clang)
mac_lld=$(command -v ld64.lld)
mac_tmp=$(mktemp -d "$MAC_CACHE/setup.XXXXXX")
trap 'rm -rf "$mac_tmp"' EXIT

if [[ -z ${SDKROOT:-} ]]; then
  cache_root=${XDG_CACHE_HOME:-$HOME/.cache}
  for sdk in "$MAC_CACHE/MacOSX$MAC_SDK_VERSION.sdk" "$cache_root"/lunaria/macos-*/MacOSX*.sdk "$HOME"/osxcross/target/SDK/MacOSX*.sdk /opt/osxcross/target/SDK/MacOSX*.sdk; do
    [[ -s "$sdk/System/Library/Frameworks/Cocoa.framework/Cocoa.tbd" ]] && { SDKROOT=$sdk; break; }
  done
fi
if [[ -z ${SDKROOT:-} ]]; then
  info "macOS SDK $MAC_SDK_VERSION を取得中 (75 MB、展開後約 700 MB)..."
  archive=MacOSX$MAC_SDK_VERSION.sdk.tar.xz
  curl -fL --retry 3 -o "$mac_tmp/$archive" "https://github.com/joseluisq/macosx-sdks/releases/download/$MAC_SDK_VERSION/$archive"
  echo "$MAC_SDK_SHA256  $mac_tmp/$archive" | sha256sum -c - || die "macOS SDK のハッシュが一致しません"
  # Swift modules, private frameworks, manuals and iOS support are not needed to build C and Objective-C.
  tar --no-same-owner -xJf "$mac_tmp/$archive" -C "$mac_tmp" --exclude='*/usr/share/*' --exclude='*.swiftmodule' \
    --exclude='*/System/Library/PrivateFrameworks/*' --exclude='*/usr/lib/swift/*' --exclude='*/Library/Perl/*' --exclude='*/System/iOSSupport/*'
  SDKROOT="$MAC_CACHE/MacOSX$MAC_SDK_VERSION.sdk"
  rm -rf "$SDKROOT"
  mv "$mac_tmp/MacOSX$MAC_SDK_VERSION.sdk" "$SDKROOT"
fi
export SDKROOT

if ! command -v rcodesign >/dev/null && [[ ! -x "$MAC_CACHE/bin/rcodesign" ]]; then
  info "rcodesign $RCODESIGN_VERSION を取得中..."
  signer="apple-codesign-$RCODESIGN_VERSION-$(uname -m)-unknown-linux-musl"
  base="https://github.com/indygreg/apple-platform-rs/releases/download/apple-codesign%2F$RCODESIGN_VERSION"
  curl -fL --retry 3 -o "$mac_tmp/signer.tar.gz" "$base/$signer.tar.gz"
  curl -fL --retry 3 -o "$mac_tmp/signer.sha256" "$base/$signer.tar.gz.sha256"
  echo "$(awk 'NR==1 {print $1}' "$mac_tmp/signer.sha256")  $mac_tmp/signer.tar.gz" | sha256sum -c - || die "rcodesign のハッシュが一致しません"
  tar --no-same-owner -xzf "$mac_tmp/signer.tar.gz" -C "$mac_tmp"
  install -m 755 "$(find "$mac_tmp" -type f -name rcodesign -print -quit)" "$MAC_CACHE/bin/rcodesign"
fi

# Universal by default: one app for Apple Silicon and Intel.
mac_arch_flags=
for arch in ${MAC_ARCHS:-arm64 x86_64}; do mac_arch_flags+=" -arch $arch"; done
cat >"$MAC_CACHE/bin/clang" <<WRAPPER
#!/bin/sh
exec "$mac_clang" --target=arm64-apple-darwin -isysroot "\$SDKROOT" -mmacosx-version-min=$MAC_MIN$mac_arch_flags -fuse-ld=lld --ld-path="$mac_lld" -Wno-unused-command-line-argument "\$@"
WRAPPER
printf '#!/bin/sh\nexec "$@"\n' >"$MAC_CACHE/bin/xcrun"
# _make-release.sh signs the finished bundles.
printf '#!/bin/sh\n' >"$MAC_CACHE/bin/codesign"
# bPdf draws its icon with sips and iconutil. Here it gets the finished one.
printf '#!/bin/sh\nfor out; do :; done\n: >"$out"\n' >"$MAC_CACHE/bin/sips"
printf '#!/bin/sh\nfor out; do :; done\ncp "%s" "$out"\n' "$PWD/platform/macos/bPdf.icns" >"$MAC_CACHE/bin/iconutil"
chmod +x "$MAC_CACHE"/bin/{clang,xcrun,codesign,sips,iconutil}
ln -sfn "$(command -v llvm-lipo)" "$MAC_CACHE/bin/lipo"
export PATH="$MAC_CACHE/bin:$PATH"
rm -rf "$mac_tmp"
trap - EXIT
