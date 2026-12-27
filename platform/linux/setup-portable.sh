# Sourced by _make-release.sh. Sets LINUX_ARGS for make: a bsuite that runs with
# glibc 2.28 (2018) or later and contains GLFW, whatever this computer has.
# GLFW opens the X11 and Wayland libraries at run time, so only libGL is linked.
LINUX_GLIBC=${LINUX_GLIBC:-2.28}
GLFW_VERSION=3.4
GLFW_SHA256=c038d34200234d071fae9345bc455e4a8f2f544ab60150765d7704e08f3dac01
need zig "https://ziglang.org/download/ から入手するか、sudo dnf install zig を実行してください。"
need wayland-scanner "sudo dnf install wayland-devel (または apt-get install libwayland-dev libwayland-bin) を実行してください。"
linux_dir=${XDG_CACHE_HOME:-$HOME/.cache}/bsuite/linux-$(uname -m)-glibc$LINUX_GLIBC
mkdir -p "$linux_dir/include"
printf '#!/bin/sh\nexec zig cc -target %s-linux-gnu.%s "$@"\n' "$(uname -m)" "$LINUX_GLIBC" >"$linux_dir/cc"
chmod +x "$linux_dir/cc"
# Only these headers: the ones of the host's glibc must not be mixed in.
for header in X11 GL KHR xkbcommon $(cd /usr/include && ls -d wayland-*.h 2>/dev/null); do
  [[ -e /usr/include/$header ]] || die "/usr/include/$header がありません。GLFW のビルドに必要な X11、OpenGL、xkbcommon、Wayland の開発パッケージを入れてください。"
  ln -sfn "/usr/include/$header" "$linux_dir/include/$header"
done
if [[ ! -s $linux_dir/libglfw3-$GLFW_VERSION.a ]]; then
  info "GLFW $GLFW_VERSION をビルド中..."
  glfw_tmp=$(mktemp -d "$linux_dir/glfw.XXXXXX")
  trap 'rm -rf "$glfw_tmp"' EXIT
  curl -fsSL --retry 3 -o "$glfw_tmp/glfw.tar.gz" "https://github.com/glfw/glfw/archive/refs/tags/$GLFW_VERSION.tar.gz"
  echo "$GLFW_SHA256  $glfw_tmp/glfw.tar.gz" | sha256sum -c --quiet - || die "GLFW のハッシュが一致しません"
  tar --no-same-owner -xzf "$glfw_tmp/glfw.tar.gz" -C "$glfw_tmp"
  (
    cd "$glfw_tmp/glfw-$GLFW_VERSION"
    for xml in deps/wayland/*.xml; do
      name=$(basename "$xml" .xml)
      wayland-scanner client-header "$xml" "src/$name-client-protocol.h"
      wayland-scanner private-code "$xml" "src/$name-client-protocol-code.h"
    done
    objects=()
    for source in src/{context,init,input,monitor,platform,vulkan,window,egl_context,osmesa_context,glx_context,xkb_unicode}.c \
      src/{null,x11,wl}_{init,monitor,window}.c src/null_joystick.c src/linux_joystick.c src/posix_{module,poll,thread,time}.c; do
      "$linux_dir/cc" -O2 -std=gnu99 -w -D_GLFW_X11 -D_GLFW_WAYLAND -D_DEFAULT_SOURCE -Iinclude -Isrc -I"$linux_dir/include" -c "$source" -o "${source%.c}.o"
      objects+=("${source%.c}.o")
    done
    ar rcs "$glfw_tmp/libglfw3.a" "${objects[@]}"
    cp -r include/GLFW "$linux_dir/include/"
    cp LICENSE.md "$linux_dir/GLFW-LICENSE.md"
  )
  mv "$glfw_tmp/libglfw3.a" "$linux_dir/libglfw3-$GLFW_VERSION.a"
  rm -rf "$glfw_tmp"
  trap - EXIT
fi
libgl=$(ldconfig -p | awk '/libGL\.so\.1 .*x86-64|libGL\.so\.1 .*AArch64/ {print $NF; exit}')
[[ -n $libgl ]] || die "libGL.so.1 が見つかりません"
ln -sfn "$libgl" "$linux_dir/libGL.so"
LINUX_ARGS=(OUT=build/portable BSUITE=build/portable/bsuite "CC=$linux_dir/cc" "GLFW_CFLAGS=-I$linux_dir/include"
  "GLFW_LIBS=$linux_dir/libglfw3-$GLFW_VERSION.a" "LDFLAGS=-s -L$linux_dir -Wl,--allow-shlib-undefined")
