#
# bDesign
# Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.
#
# make [native] | linux | windows | macos | ios | ios-sim | web | web-run | android | test | clean

UI      ?= ../luna-ui
# Languages: the texts are English in the source and translated by lang.csv
.DEFAULT_GOAL := native
LANG_CSV := $(wildcard lang.csv)
LANG_OUT := build/lang.h
include $(UI)/lang/lang.mk
SRC      = bd_core.c bdesign.c
DEP      = $(SRC) bd.h $(LANG_HEADER) $(wildcard ../common/*.h $(UI)/*.h) Makefile
CFLAGS  ?= -O2
ALL      = -std=gnu11 -Wall -Wextra -Wno-unused-function $(LANG_FLAGS) -I$(UI) $(CFLAGS)
BUNDLE_ID ?= org.berryos.bdesign
B        = build

ifeq ($(OS),Windows_NT)
native: windows
WINCC   ?= gcc
else ifeq ($(shell uname -s),Darwin)
native: macos
else
native: linux
endif

linux: $(B)/linux/bdesign
$(B)/linux/bdesign: $(DEP)
	mkdir -p $(@D)
	$(CC) $(ALL) $(shell pkg-config --cflags glfw3) $(SRC) -o $@ $(shell pkg-config --libs glfw3) -lGL -lm -pthread
	cp -r data $(@D)/

WINCC   ?= x86_64-w64-mingw32-gcc
windows: $(B)/windows/bdesign.exe
$(B)/windows/bdesign.exe: $(DEP)
	mkdir -p $(@D)
	$(WINCC) $(ALL) $(SRC) -o $@ -mwindows -static -lopengl32 -lgdi32 -luser32 -limm32 -lshell32 -lole32 -lm
	cp -r data $(@D)/

define PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>bDesign</string><key>CFBundleDisplayName</key><string>bDesign</string>
<key>CFBundleExecutable</key><string>bdesign</string><key>CFBundleIdentifier</key><string>$(BUNDLE_ID)</string>
<key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string><key>NSHighResolutionCapable</key><true/>
<key>UILaunchScreen</key><dict/><key>UIFileSharingEnabled</key><true/>
<key>LSSupportsOpeningDocumentsInPlace</key><true/>
</dict></plist>
endef
export PLIST

APP      = $(B)/macos/bDesign.app/Contents
macos: $(APP)/MacOS/bdesign
$(APP)/MacOS/bdesign: $(DEP)
	mkdir -p $(@D) $(APP)/Resources
	clang $(ALL) -x objective-c $(SRC) -o $@ -framework Cocoa -framework OpenGL -framework CoreText
	cp -r data $(APP)/Resources/
	echo "$$PLIST" > $(APP)/Info.plist
	codesign --force --sign - $(B)/macos/bDesign.app
run: macos
	open $(B)/macos/bDesign.app

IOS_SIGN_IDENTITY ?= -
IOSAPP   = $(B)/$@/bDesign.app
ios:     IOSCC = xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=13.0
ios-sim: IOSCC = xcrun --sdk iphonesimulator clang -mios-simulator-version-min=13.0
ios ios-sim: $(DEP)
	mkdir -p $(IOSAPP)
	$(IOSCC) $(ALL) -DGLES_SILENCE_DEPRECATION -x objective-c $(SRC) -o $(IOSAPP)/bdesign -framework UIKit -framework Foundation -framework CoreGraphics -framework QuartzCore -framework OpenGLES -framework CoreText
	cp -r data $(IOSAPP)/
	echo "$$PLIST" > $(IOSAPP)/Info.plist
	codesign --force --sign "$(IOS_SIGN_IDENTITY)" $(IOSAPP)

EMCC    ?= emcc
web: $(B)/web/$(notdir $(CURDIR)).html
$(B)/web/$(notdir $(CURDIR)).html: $(DEP) index.html Makefile ../pack_web.py
	mkdir -p $(@D)
	$(EMCC) $(ALL) $(SRC) -o $(@D)/bdesign.js -sUSE_WEBGL2=1 -sFULL_ES3=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=2MB \
	  -sEXPORTED_FUNCTIONS=_main,_malloc,_free \
	  -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8,HEAPU8 --preload-file data
	cp index.html $(@D)/
	python3 ../pack_web.py $@
web-run: web
	@echo http://127.0.0.1:8000/$(notdir $(CURDIR)).html
	cd $(B)/web && python3 -m http.server 8000 --bind 127.0.0.1

# Needs the Android SDK and NDK. Without a key of your own (KEYSTORE, KEYPASS) a debug key is made.
SDK     ?= $(or $(ANDROID_SDK_ROOT),$(ANDROID_HOME))
NDK     ?= $(or $(ANDROID_NDK_ROOT),$(lastword $(sort $(wildcard $(SDK)/ndk/*))))
ABIS    ?= arm64-v8a
API      = 24
TARGET  ?= 35
A        = $(B)/android
TOOLS    = $(lastword $(sort $(wildcard $(SDK)/build-tools/*)))
NDKBIN   = $(firstword $(wildcard $(NDK)/toolchains/llvm/prebuilt/*))/bin
KEYSTORE ?= $(A)/debug.keystore
KEYPASS ?= android
define MANIFEST
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="$(BUNDLE_ID)" android:versionCode="1" android:versionName="1.0">
<uses-feature android:glEsVersion="0x00030000" android:required="true"/>
<application android:label="bDesign" android:hasCode="false" android:extractNativeLibs="true" android:theme="@android:style/Theme.NoTitleBar">
<activity android:name="android.app.NativeActivity" android:exported="true" android:windowSoftInputMode="adjustResize"
 android:configChanges="orientation|keyboard|keyboardHidden|screenSize|screenLayout|smallestScreenSize|density|uiMode">
<meta-data android:name="android.app.lib_name" android:value="bdesign"/>
<intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter>
</activity></application></manifest>
endef
export MANIFEST

$(A)/lib/arm64-v8a/libbdesign.so: TRIPLE = aarch64-linux-android
$(A)/lib/x86_64/libbdesign.so: TRIPLE = x86_64-linux-android
$(A)/lib/armeabi-v7a/libbdesign.so: TRIPLE = armv7a-linux-androideabi
$(A)/lib/%/libbdesign.so: $(DEP)
	mkdir -p $(@D)
	$(NDKBIN)/$(TRIPLE)$(API)-clang $(ALL) -shared -fPIC -Wl,-z,max-page-size=16384 $(SRC) -o $@ -landroid -lEGL -lGLESv3 -ldl -llog -lm
android-lib: $(ABIS:%=$(A)/lib/%/libbdesign.so)
android: android-lib
	mkdir -p $(A)/assets
	cp -r data $(A)/assets/
	echo "$$MANIFEST" > $(A)/AndroidManifest.xml
	$(TOOLS)/aapt2 link -I $(SDK)/platforms/android-$(TARGET)/android.jar --manifest $(A)/AndroidManifest.xml --min-sdk-version $(API) --target-sdk-version $(TARGET) -A $(A)/assets -o $(A)/base.apk
	cd $(A) && zip -q -r base.apk lib
	$(TOOLS)/zipalign -f -P 16 4 $(A)/base.apk $(A)/aligned.apk
	@command -v java >/dev/null || { echo 'No Java (JDK 17 or later): $(A)/aligned.apk is not signed and cannot be installed yet'; exit 1; }
	test -f $(KEYSTORE) || keytool -genkeypair -keystore $(KEYSTORE) -storepass $(KEYPASS) -alias bdesign -keyalg RSA -validity 10000 -dname CN=bDesign
	$(TOOLS)/apksigner sign --ks $(KEYSTORE) --ks-pass pass:$(KEYPASS) --out $(A)/bdesign.apk $(A)/aligned.apk

# No window needed: builds a document by commands, saves, reloads and exports it.
T        = $(B)/test
test: linux
	mkdir -p $(T)
	printf '%s\n' 'file.new w=400 h=300 pages=2' \
	  'item.add shape=text x=40 y=40 w=320 h=200' 'text.insert s="Hello 日本語の組版"' 'text.set size=24' \
	  'item.add shape=rect x=50 y=150 w=80 h=60' 'item.set corner=1 radius=8' 'edit.duplicate' 'edit.undo' 'edit.redo' \
	  'page.add' 'file.save path="$(T)/a.bdesign"' 'export.pdf path="$(T)/a.pdf"' 'export.png path="$(T)/a.png" page=1 dpi=72' | $(B)/linux/bdesign --script -
	$(B)/linux/bdesign -c 'file.save path="$(T)/b.bdesign"' $(T)/a.bdesign
	cmp $(T)/a.bdesign $(T)/b.bdesign
	head -c 5 $(T)/a.pdf | grep -q %PDF-
	$(B)/linux/bdesign -c help.sample -c 'export.pdf path="$(T)/sample.pdf"' -c help.sample2 -c 'export.pdf path="$(T)/sample2.pdf"'
	printf '品名,数量\nりんご,10\n"み,かん",3\n' > $(T)/t.csv
	printf '%s\n' 'file.new w=400 h=300' 'file.place path="$(T)/t.csv"' 'table.insert k=row at=1' 'table.merge r0=1 c0=0 r1=1 c1=1' 'edit.deselect' \
	  'item.add shape=text x=40 y=200 w=320 h=60' 'text.insert s="office 東京"' 'edit.select_all' 'text.ruby s="よみ"' 'edit.deselect' 'edit.select_all' 'edit.deselect' \
	  'export.pdf path="$(T)/x1.pdf" x=1' 'export.pdf path="$(T)/x4.pdf" x=4' 'export.png path="$(T)/i1.png"' 'export.idml path="$(T)/i.idml"' \
	  'file.open path="$(T)/i.idml"' 'export.png path="$(T)/i2.png"' | $(B)/linux/bdesign --script -
	cmp $(T)/i1.png $(T)/i2.png
	grep -aq 'PDF/X-1a:2003' $(T)/x1.pdf && ! grep -aq DeviceRGB $(T)/x1.pdf
	grep -aq GTS_PDFXVersion $(T)/x4.pdf && grep -aq OutputIntent $(T)/x4.pdf
	@echo "test: ok"

clean:
	rm -rf $(B)

.PHONY: native linux windows macos run ios ios-sim web web-run android android-lib test clean
