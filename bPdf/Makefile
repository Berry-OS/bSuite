# bPdf
# Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
#
#   make             the app for this computer (macOS: build/bPdf.app, Linux: build/bpdf)
#   make run         builds and starts it
#   make cli         build/bpdf-cli: only the command line, no window libraries
#   make test        runs every tool (test.sh)
#   make web         build/web: WebAssembly (needs emcc); "make serve" shows it on http://localhost:8000
#   make win         build/win/bpdf.exe with MinGW-w64
#   make ios         build/ios/bPdf.app (needs Xcode); IOS_SDK=iphonesimulator for the simulator
#   make android     build/android/bPdf.apk (needs the Android SDK, NDK and a JDK)
#   make install     Linux: PREFIX=/usr/local; macOS: /Applications
#   make format      astyle, two spaces
#
# Everything the platforms want besides the sources (Info.plist, manifest, Java, Windows headers, icon)
# is written into build/ from the texts below.

VERSION := $(shell sed -n 's/^\#define BPDF_VERSION "\(.*\)"/\1/p' bpdf_core.h)
APPS    := ..
UI      := $(APPS)/luna-ui
CATS    ?= thirdparty
B       := build
OPT     ?= -O2
# Languages: the texts are English in the source and translated by lang.csv
.DEFAULT_GOAL := all
LANG_CSV := $(wildcard lang.csv)
LANG_OUT := $(B)/lang.h
include $(UI)/lang/lang.mk
CORE_F  := $(OPT) -std=gnu11 -w -DNDEBUG -I$(CATS) -I$(UI)
GUI_F   := $(OPT) -std=gnu11 -w -DNDEBUG $(LANG_FLAGS) -I$(UI)
DEPS    := bpdf_core.h Makefile $(LANG_HEADER) $(wildcard $(CATS)/cats/*.h) $(wildcard ../common/*.h $(UI)/*.h)
ICONS   := $(UI)/fonts/LunaSymbols-Solid.otf
OS      := $(shell uname -s)
PREFIX  ?= /usr/local
BUNDLE_ID ?= net.berrylab.bpdf

$(shell mkdir -p $(B) && echo '*' > $(B)/.gitignore)

.PHONY: all run cli test web serve win ios android install format clean
.DELETE_ON_ERROR:

# ---- texts of the generated files
define ICON_SVG
<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512"><defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#6366f1"/><stop offset="1" stop-color="#a855f7"/></linearGradient></defs><rect x="24" y="24" width="464" height="464" rx="110" fill="url(#g)"/><path d="M160 104 H300 L368 172 V392 A16 16 0 0 1 352 408 H160 A16 16 0 0 1 144 392 V120 A16 16 0 0 1 160 104 Z" fill="#ffffff"/><path d="M300 104 L368 172 H316 A16 16 0 0 1 300 156 Z" fill="#c7c9fb"/><rect x="184" y="220" width="144" height="20" rx="10" fill="#6366f1"/><rect x="184" y="268" width="144" height="20" rx="10" fill="#8b7cf4"/><rect x="184" y="316" width="92" height="20" rx="10" fill="#a855f7"/></svg>
endef
export ICON_SVG

define MAC_PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>bPdf</string>
<key>CFBundleExecutable</key><string>bPdf</string>
<key>CFBundleIdentifier</key><string>$(BUNDLE_ID)</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$(VERSION)</string>
<key>CFBundleVersion</key><string>$(VERSION)</string>
<key>CFBundleIconFile</key><string>bPdf</string>
<key>CFBundleDevelopmentRegion</key><string>en</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>ja</string></array>
<key>LSMinimumSystemVersion</key><string>11.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>CFBundleDocumentTypes</key><array><dict><key>CFBundleTypeName</key><string>PDF</string><key>CFBundleTypeRole</key><string>Editor</string>
<key>LSHandlerRank</key><string>Alternate</string><key>LSItemContentTypes</key><array><string>com.adobe.pdf</string></array></dict>
<dict><key>CFBundleTypeName</key><string>EPUB</string><key>CFBundleTypeRole</key><string>Viewer</string>
<key>LSHandlerRank</key><string>Alternate</string><key>LSItemContentTypes</key><array><string>org.idpf.epub-container</string></array></dict></array>
</dict></plist>
endef
export MAC_PLIST

define IOS_PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>bPdf</string>
<key>CFBundleExecutable</key><string>bPdf</string>
<key>CFBundleIdentifier</key><string>$(BUNDLE_ID)</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$(VERSION)</string>
<key>CFBundleVersion</key><string>$(VERSION)</string>
<key>CFBundleLocalizations</key><array><string>en</string><string>ja</string></array>
<key>MinimumOSVersion</key><string>13.0</string>
<key>LSRequiresIPhoneOS</key><true/>
<key>UIDeviceFamily</key><array><integer>1</integer><integer>2</integer></array>
<key>UILaunchScreen</key><dict/>
<key>UISupportedInterfaceOrientations</key><array><string>UIInterfaceOrientationPortrait</string><string>UIInterfaceOrientationLandscapeLeft</string><string>UIInterfaceOrientationLandscapeRight</string></array>
</dict></plist>
endef
export IOS_PLIST

define DESKTOP
[Desktop Entry]
Type=Application
Name=bPdf
Comment=PDF tools, viewer and editor
Comment[ja]=PDF のツール・閲覧・編集
Exec=bpdf %f
Icon=bpdf
Categories=Office;Viewer;
MimeType=application/pdf;application/epub+zip;
endef
export DESKTOP

# What MinGW does not have: iconv on the converter of Windows, mmap as a read of the whole file.
define WIN_COMPAT
#ifndef BPDF_WIN_COMPAT_H
#define BPDF_WIN_COMPAT_H
#include <errno.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int, unsigned long, const char *, int, wchar_t *, int);
__declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned int, unsigned long, const wchar_t *, int, char *, int, const char *, int *);
typedef long long iconv_t; /* code page of the source << 32 | of the target */
static inline int bp_code_page(const char *n)
{
  static const struct { const char *n; int cp; } t[] = {{"UTF-8", 65001}, {"UTF-16LE", 1200}, {"UTF-16BE", 1201}, {"ISO-8859-1", 28591}, {"CP932", 932}, {"SHIFT_JIS", 932},
    {"EUC-JP", 20932}, {"GBK", 936}, {"BIG5", 950}, {"UHC", 949}};
  for (unsigned i = 0; i < sizeof t / sizeof *t; i++) if (!_stricmp(n, t[i].n)) return t[i].cp;
  return 0;
}
static inline iconv_t iconv_open(const char *to, const char *from)
{
  int a = bp_code_page(from), b = bp_code_page(to);
  return a && b ? (iconv_t)a << 32 | b : -1;
}
static inline int iconv_close(iconv_t c) { (void)c; return 0; }
static inline void bp_swap(void *p, size_t n) { unsigned char *b = p; for (size_t i = 0; i + 1 < n; i += 2) { unsigned char x = b[i]; b[i] = b[i + 1]; b[i + 1] = x; } }
static inline size_t iconv(iconv_t c, char **in, size_t *il, char **out, size_t *ol) /* the whole text or nothing */
{
  int from = (int)(c >> 32), to = (int)(c & 0xffffffff), wn, on, bad = 0;
  if (!in || !*in || !*il) return 0;
  wchar_t *w = malloc((*il + 1) * 2);
  if (!w) return (size_t)-1;
  if (from == 1200 || from == 1201) { memcpy(w, *in, *il); wn = (int)(*il / 2); if (from == 1201) bp_swap(w, *il); if (*il & 1) wn = 0; }
  else wn = MultiByteToWideChar(from, from == 28591 ? 0 : 8, *in, (int)*il, w, (int)*il);
  errno = EILSEQ;
  if (wn <= 0) { free(w); return (size_t)-1; }
  if (to == 1200 || to == 1201) { on = wn * 2; if ((size_t)on > *ol) { errno = E2BIG; on = 0; } else { memcpy(*out, w, on); if (to == 1201) bp_swap(*out, on); } }
  else on = WideCharToMultiByte(to, to == 65001 ? 0x80 : 0x400, w, wn, *out, (int)*ol, NULL, to == 65001 ? NULL : &bad);
  free(w);
  if (on <= 0 || bad) return (size_t)-1;
  *in += *il; *il = 0; *out += on; *ol -= on;
  return 0;
}
#define PROT_READ 1
#define MAP_PRIVATE 2
#define MAP_FAILED ((void *)-1)
static inline void *mmap(void *a, size_t n, int p, int f, int fd, long o)
{
  char *d = malloc(n ? n : 1);
  size_t l = 0;
  int r;
  (void)a; (void)p; (void)f; (void)o;
  _setmode(fd, 0x8000);
  while (d && l < n && (r = _read(fd, d + l, n - l > 1 << 30 ? 1 << 30 : (unsigned)(n - l))) > 0) l += r;
  if (l < n) { free(d); d = NULL; }
  return d ? d : MAP_FAILED;
}
static inline int munmap(void *p, size_t n) { (void)n; free(p); return 0; }
#define fchmod(fd, mode) 0
#endif
endef
export WIN_COMPAT

define ANDROID_MANIFEST
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="net.berrylab.bpdf" android:versionCode="1" android:versionName="$(VERSION)">
<uses-feature android:glEsVersion="0x00030000" android:required="true"/>
<application android:label="bPdf" android:allowBackup="false" android:extractNativeLibs="true" android:theme="@android:style/Theme.NoTitleBar">
<activity android:name=".BpdfActivity" android:exported="true" android:configChanges="orientation|keyboardHidden|screenSize|screenLayout|smallestScreenSize|uiMode">
<meta-data android:name="android.app.lib_name" android:value="bpdf"/>
<intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter>
</activity></application></manifest>
endef
export ANDROID_MANIFEST

# The system's file pages answer only to an activity, so this part has to be Java.
define ANDROID_JAVA
package net.berrylab.bpdf;
import android.app.NativeActivity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import java.io.*;
import java.nio.charset.StandardCharsets;
public class BpdfActivity extends NativeActivity {
  static { System.loadLibrary("bpdf"); }
  static final int PICK = 1, SAVE = 2;
  static int purpose, index;
  static byte[] pending;
  static native void file(int purpose, int index, byte[] name, byte[] data);
  void pick(int p, int i, boolean many) {
    runOnUiThread(() -> {
      purpose = p; index = i;
      startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, many), PICK);
    });
  }
  void save(byte[] name, byte[] data) {
    runOnUiThread(() -> {
      String n = new String(name, StandardCharsets.UTF_8);
      pending = data;
      startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(n.endsWith(".pdf") ? "application/pdf" : "application/octet-stream").putExtra(Intent.EXTRA_TITLE, n), SAVE);
    });
  }
  void read(Uri u) {
    String n = "file";
    try (Cursor c = getContentResolver().query(u, null, null, null, null)) {
      int k = c == null ? -1 : c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
      if (k >= 0 && c.moveToFirst()) n = c.getString(k);
    } catch (Exception e) { }
    try (InputStream in = getContentResolver().openInputStream(u)) {
      ByteArrayOutputStream o = new ByteArrayOutputStream();
      byte[] b = new byte[65536];
      for (int r; (r = in.read(b)) > 0; ) o.write(b, 0, r);
      file(purpose, index, n.getBytes(StandardCharsets.UTF_8), o.toByteArray());
    } catch (IOException e) { }
  }
  @Override protected void onActivityResult(int request, int result, Intent d) {
    if (result != RESULT_OK || d == null) return;
    if (request == SAVE) {
      try (OutputStream o = getContentResolver().openOutputStream(d.getData(), "wt")) { o.write(pending); } catch (IOException e) { android.widget.Toast.makeText(this, e.toString(), 1).show(); }
      pending = null;
    } else if (d.getClipData() != null) for (int i = 0; i < d.getClipData().getItemCount(); i++) read(d.getClipData().getItemAt(i).getUri());
    else if (d.getData() != null) read(d.getData());
  }
}
endef
export ANDROID_JAVA

# ---- this computer
.DEFAULT_GOAL := all
.PHONY: native linux macos windows
windows: win
ifneq ($(filter MINGW% MSYS% CYGWIN%,$(OS)),)
native: windows
else ifeq ($(OS),Darwin)
native macos: all
linux:
	@echo "Build bPdf for Linux on Linux" >&2; exit 1
else
native linux: all
macos:
	@echo "Build bPdf for macOS on macOS" >&2; exit 1
endif
ifeq ($(OS),Darwin)
CC      := clang
APP     := $(B)/bPdf.app
MAC_F   := -mmacosx-version-min=11.0
ARCHS   ?= $(shell uname -m)
MAC_F   += $(foreach a,$(ARCHS),-arch $(a))
SIGN_IDENTITY ?= -

all: $(APP)/Contents/MacOS/bPdf
$(B)/core.o: bpdf_core.c $(DEPS)
	@mkdir -p $(B)
	$(CC) $(CORE_F) $(MAC_F) -c $< -o $@
$(APP)/Contents/MacOS/bPdf: bpdf.c $(B)/core.o $(B)/bPdf.icns $(ICONS)
	@mkdir -p $(APP)/Contents/MacOS $(APP)/Contents/Resources/fonts
	$(CC) $(GUI_F) $(MAC_F) -fobjc-arc -fblocks -x objective-c bpdf.c -x none $(B)/core.o -o $@ -framework Cocoa -framework OpenGL -framework CoreText -liconv
	cp $(ICONS) $(APP)/Contents/Resources/fonts/
	cp $(B)/bPdf.icns $(APP)/Contents/Resources/
	@printf '%s\n' "$$MAC_PLIST" > $(APP)/Contents/Info.plist
	codesign --force --sign "$(SIGN_IDENTITY)" $(APP)
$(B)/bPdf.icns: $(B)/bpdf-cli
	@mkdir -p $(B)/bPdf.iconset
	@printf '%s\n' "$$ICON_SVG" > $(B)/icon.svg
	sips -s format png $(B)/icon.svg --out $(B)/icon.png >/dev/null 2>&1 || qlmanage -t -s 512 -o $(B) $(B)/icon.svg >/dev/null && [ -f $(B)/icon.png ] || mv $(B)/icon.svg.png $(B)/icon.png
	@for s in 16 32 128 256 512; do sips -z $$s $$s $(B)/icon.png --out $(B)/bPdf.iconset/icon_$${s}x$$s.png >/dev/null; done
	iconutil -c icns $(B)/bPdf.iconset -o $@
run: all
	open $(APP)
install: all
	ditto $(APP) /Applications/bPdf.app
LIBS := -liconv -lm
else
GLFW_CFLAGS ?= $(shell pkg-config --cflags glfw3 2>/dev/null)
GLFW_LIBS   ?= $(shell pkg-config --libs glfw3 2>/dev/null || echo -lglfw)
all: $(B)/bpdf
$(B)/core.o: bpdf_core.c $(DEPS)
	@mkdir -p $(B)
	$(CC) $(CORE_F) -c $< -o $@
$(B)/bpdf: bpdf.c $(B)/core.o
	@mkdir -p $(B)/fonts
	$(CC) $(GUI_F) $(GLFW_CFLAGS) bpdf.c $(B)/core.o -o $@ $(GLFW_LIBS) -lGL -lm -lpthread -ldl
	cp $(ICONS) $(B)/fonts/
run: all
	cd $(B) && ./bpdf
install: all
	install -Dm755 $(B)/bpdf $(DESTDIR)$(PREFIX)/bin/bpdf
	install -Dm644 $(ICONS) $(DESTDIR)$(PREFIX)/share/fonts/luna/LunaSymbols-Solid.otf
	install -d $(DESTDIR)$(PREFIX)/share/applications $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	printf '%s\n' "$$DESKTOP" > $(DESTDIR)$(PREFIX)/share/applications/bpdf.desktop
	printf '%s\n' "$$ICON_SVG" > $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/bpdf.svg
LIBS := -lm
endif

cli: $(B)/bpdf-cli
$(B)/bpdf-cli: bpdf.c $(B)/core.o
	$(CC) $(OPT) -std=gnu11 -Wall -DBPDF_CLI_ONLY $(LANG_FLAGS) $(MAC_F) bpdf.c $(B)/core.o -o $@ $(LIBS)
$(B)/form-test: test.c $(B)/core.o
	$(CC) $(OPT) -std=gnu11 -Wall $(MAC_F) test.c $(B)/core.o -o $@ $(LIBS)
test: cli $(B)/form-test
	sh test.sh $(B)/bpdf-cli "$(abspath $(B)/form-test)"

# ---- Windows (from any system: WIN_CC="zig cc -target x86_64-windows-gnu" works, too)
WIN_CC ?= x86_64-w64-mingw32-gcc
WINB   := $(B)/win
win: $(WINB)/bpdf.exe
$(WINB)/bpdf.exe: bpdf.c bpdf_core.c $(DEPS)
	@mkdir -p $(WINB)/inc/sys $(WINB)/fonts
	@printf '%s\n' "$$WIN_COMPAT" > $(WINB)/inc/compat.h
	@echo '#include "compat.h"' > $(WINB)/inc/iconv.h
	@echo '#include "../compat.h"' > $(WINB)/inc/sys/mman.h
	$(WIN_CC) $(CORE_F) -I$(WINB)/inc -include $(WINB)/inc/compat.h -c bpdf_core.c -o $(WINB)/core.o
	$(WIN_CC) $(GUI_F) -c bpdf.c -o $(WINB)/gui.o
	$(WIN_CC) $(WINB)/core.o $(WINB)/gui.o -o $@ -Wl,--subsystem,windows -static -lopengl32 -lgdi32 -luser32 -limm32 -lshell32 -lcomdlg32 -ladvapi32 -lole32
	cp $(ICONS) $(WINB)/fonts/

# ---- browser. The Japanese font (SIL Open Font License) is downloaded once; FONT_CJK=file uses another one.
EMCC     ?= emcc
WEBB     := $(B)/web
FONT_URL := https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/SubsetOTF/JP/NotoSansJP-Regular.otf
FONT_CJK ?= $(B)/NotoSansJP-Regular.otf
$(B)/NotoSansJP-Regular.otf:
	@mkdir -p $(B)
	curl -fL --retry 3 -o $@ $(FONT_URL)
web: $(WEBB)/$(notdir $(CURDIR)).html
$(WEBB)/$(notdir $(CURDIR)).html: bpdf.c bpdf_core.c web.html $(DEPS) $(FONT_CJK) ../pack_web.py Makefile
	@mkdir -p $(WEBB) $(B)/webfonts
	cp $(ICONS) $(UI)/fonts/Inter-Regular.ttf $(UI)/fonts/FiraCode-Regular.ttf $(B)/webfonts/
	cp $(FONT_CJK) $(B)/webfonts/NotoSansCJK-Regular.ttc
	$(EMCC) $(CORE_F) -c bpdf_core.c -o $(WEBB)/core.o
	$(EMCC) $(GUI_F) -c bpdf.c -o $(WEBB)/gui.o
	$(EMCC) $(OPT) $(WEBB)/core.o $(WEBB)/gui.o -o $(WEBB)/bpdf.js --preload-file $(B)/webfonts@/fonts \
	  -sUSE_WEBGL2=1 -sFULL_ES3=1 -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sINITIAL_MEMORY=32MB -sSTACK_SIZE=8388608 \
	  -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_luna_web_commit_utf8,_bpdf_web_file,_bpdf_web_dirty \
	  -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8,HEAPU8 -sENVIRONMENT=web
	rm -f $(WEBB)/core.o $(WEBB)/gui.o
	cp web.html $(WEBB)/index.html
	@printf '%s\n' "$$ICON_SVG" > $(WEBB)/icon.svg
	python3 ../pack_web.py $@
serve: web
	cd $(WEBB) && python3 -m http.server 8000 --bind 127.0.0.1

# ---- iOS
IOS_SDK ?= iphoneos
IOSB    := $(B)/ios/bPdf.app
IOS_MIN := $(if $(filter iphonesimulator,$(IOS_SDK)),-mios-simulator-version-min=13.0,-miphoneos-version-min=13.0)
IOS_CC  = xcrun --sdk $(IOS_SDK) clang -arch arm64 $(IOS_MIN)
ios:
	@mkdir -p $(IOSB)/fonts
	$(IOS_CC) $(CORE_F) -c bpdf_core.c -o $(B)/ios/core.o
	$(IOS_CC) $(GUI_F) -DBPDF_IOS -fobjc-arc -x objective-c bpdf.c -x none $(B)/ios/core.o -o $(IOSB)/bPdf -framework UIKit -framework Foundation -framework QuartzCore -framework OpenGLES -framework CoreGraphics -framework CoreText -liconv
	cp $(ICONS) $(IOSB)/fonts/
	@printf '%s\n' "$$IOS_PLIST" > $(IOSB)/Info.plist
	codesign --force --sign "$(or $(IOS_SIGN_IDENTITY),-)" $(if $(IOS_ENTITLEMENTS),--entitlements $(IOS_ENTITLEMENTS)) $(IOSB)

# ---- Android 9 or later (iconv is part of its libc since then)
ANDROID_HOME ?= $(HOME)/Library/Android/sdk
NDK     ?= $(lastword $(sort $(wildcard $(ANDROID_HOME)/ndk/*)))
AN_API  ?= 34
AN_ABI  ?= arm64-v8a
AN_TRI  := $(if $(filter x86_64,$(AN_ABI)),x86_64,aarch64)
AN_TOOL = $(lastword $(sort $(wildcard $(ANDROID_HOME)/build-tools/*)))
AN_JAR  = $(ANDROID_HOME)/platforms/android-$(AN_API)/android.jar
AN_CC   ?= $(firstword $(wildcard $(NDK)/toolchains/llvm/prebuilt/*/bin/$(AN_TRI)-linux-android28-clang))
KEYSTORE ?= $(HOME)/.android/debug.keystore
KEYPASS  ?= android
ANB     := $(B)/android
android:
	@[ -n "$(AN_CC)" ] || { echo "Android NDK not found: set NDK=..."; exit 1; }
	@rm -rf $(ANB); mkdir -p $(ANB)/java $(ANB)/classes $(ANB)/pkg/lib/$(AN_ABI) $(ANB)/assets/fonts
	$(AN_CC) $(CORE_F) -fPIC -c bpdf_core.c -o $(ANB)/core.o
	$(AN_CC) $(GUI_F) -fPIC -shared bpdf.c $(ANB)/core.o -o $(ANB)/pkg/lib/$(AN_ABI)/libbpdf.so -Wl,-z,max-page-size=16384 -landroid -llog -lEGL -lGLESv3 -lm
	@printf '%s\n' "$$ANDROID_JAVA" > $(ANB)/java/BpdfActivity.java
	@printf '%s\n' "$$ANDROID_MANIFEST" > $(ANB)/AndroidManifest.xml
	javac -source 8 -target 8 -nowarn -bootclasspath $(AN_JAR):$(AN_TOOL)/core-lambda-stubs.jar -d $(ANB)/classes $(ANB)/java/BpdfActivity.java
	$(AN_TOOL)/d8 --min-api 28 --lib $(AN_JAR) --output $(ANB)/pkg $(ANB)/classes/net/berrylab/bpdf/*.class
	cp $(ICONS) $(UI)/fonts/Inter-Regular.ttf $(ANB)/assets/fonts/
	$(AN_TOOL)/aapt2 link -I $(AN_JAR) --manifest $(ANB)/AndroidManifest.xml --min-sdk-version 28 --target-sdk-version $(AN_API) -A $(ANB)/assets -o $(ANB)/raw.apk
	cd $(ANB)/pkg && zip -qr ../raw.apk classes.dex lib
	$(AN_TOOL)/zipalign -f 4 $(ANB)/raw.apk $(ANB)/bPdf.apk
	$(AN_TOOL)/apksigner sign --ks $(KEYSTORE) --ks-pass pass:$(KEYPASS) $(ANB)/bPdf.apk

format:
	astyle --indent=spaces=2 --suffix=none bpdf.c bpdf_core.c bpdf_core.h
clean:
	rm -rf $(B)
