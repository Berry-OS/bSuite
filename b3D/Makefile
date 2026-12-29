# b3D. `make` builds for this computer; README.md tells about the others.
APP      := b3D
BUNDLE_ID ?= org.berryos.b3d
B        := build
UI       := ../luna-ui
# Languages: the texts are English in the source and translated by lang.csv
.DEFAULT_GOAL := native
LANG_CSV := $(wildcard lang.csv)
LANG_OUT := build/lang.h
include $(UI)/lang/lang.mk
PLATFORM := $(UI)/examples/platform
SRC      := b3d.c scene.c
DEP      := $(SRC) scene.h trace.h bpy.py ../bCad/cad.c ../bCad/cad.h $(LANG_HEADER) $(wildcard ../common/*.h $(UI)/*.h)
FONTS    := $(UI)/fonts/LunaSymbols-Solid.otf $(UI)/fonts/LunaSymbols-Brands.otf
OPT      ?= -O2 -fno-math-errno -fno-trapping-math
CFLAGS   ?= $(OPT) -std=gnu11 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation
PLIST     = sed -e 's/$${BUNDLE_ID}/$(BUNDLE_ID)/g' -e 's/$${APP_NAME}/$(APP)/g'
UNAME    := $(shell uname -s 2>/dev/null)

ifeq ($(OS),Windows_NT)
native: windows
WINDOWS_CC ?= gcc
else ifeq ($(UNAME),Darwin)
native: macos
else
native: linux
endif
.PHONY: install uninstall native macos run linux windows web web-run ios ios-sim android test clean

# macOS
MAC := $(B)/macos/$(APP).app/Contents
macos: $(MAC)/MacOS/$(APP)
MACOBJ := $(SRC:%.c=$(B)/macos/%.o)
$(B)/macos/b3d.o: b3d.c scene.h bpy.py $(LANG_HEADER) $(wildcard ../common/*.h $(UI)/*.h)
	@mkdir -p $(@D)
	xcrun clang $(CFLAGS) -DGL_SILENCE_DEPRECATION $(LANG_FLAGS) -I$(UI) -x objective-c -c $< -o $@
$(B)/macos/%.o: %.c scene.h ../bCad/cad.c ../bCad/cad.h $(wildcard ../common/*.h)
	@mkdir -p $(@D)
	xcrun clang $(CFLAGS) $(LANG_FLAGS) -I$(UI) -c $< -o $@
$(MAC)/MacOS/$(APP): $(MACOBJ)
	@mkdir -p $(MAC)/MacOS $(MAC)/Resources/fonts
	@$(PLIST) $(PLATFORM)/macos/Info.plist > $(MAC)/Info.plist
	@cp $(FONTS) $(MAC)/Resources/fonts/
	xcrun clang $(MACOBJ) -o $@ -framework Cocoa -framework OpenGL -framework CoreText
	@codesign --force --sign - $(B)/macos/$(APP).app
run: macos
	open $(B)/macos/$(APP).app

# Linux (GLFW 3)
linux: $(B)/linux/b3d
$(B)/linux/b3d: $(SRC:%.c=$(B)/linux/%.o)
	@mkdir -p $(B)/linux/fonts
	@cp $(FONTS) $(B)/linux/fonts/
	$(CC) $(CFLAGS) $^ -o $@ $$(pkg-config --libs glfw3) -lGL -lm -pthread -ldl
$(B)/linux/scene.o: scene.h trace.h ../bCad/cad.c ../bCad/cad.h $(wildcard ../common/*.h)
$(B)/linux/b3d.o: scene.h bpy.py ../bCad/cad.h $(LANG_HEADER) $(wildcard ../common/*.h $(UI)/*.h)
$(B)/linux/%.o: %.c $(wildcard ../common/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LANG_FLAGS) -I$(UI) $$(pkg-config --cflags glfw3) -c $< -o $@

# .b3d files open with it in the file manager. For yourself alone: make install PREFIX=$HOME/.local
PREFIX  ?= /usr/local
SHARE    = $(DESTDIR)$(PREFIX)/share
install: linux
	install -Dm755 $(B)/linux/b3d $(DESTDIR)$(PREFIX)/lib/b3d/b3d
	install -Dm644 -t $(DESTDIR)$(PREFIX)/lib/b3d/fonts $(FONTS)
	install -d $(DESTDIR)$(PREFIX)/bin $(SHARE)/applications
	ln -sfn ../lib/b3d/b3d $(DESTDIR)$(PREFIX)/bin/b3d
	sed 's|^Exec=b3d|Exec=$(PREFIX)/bin/b3d|' ../platform/linux/b3d.desktop > $(SHARE)/applications/b3d.desktop
	install -Dm644 ../platform/linux/bsuite.xml $(SHARE)/mime/packages/bsuite.xml
	$(if $(DESTDIR),,-update-mime-database $(SHARE)/mime; update-desktop-database $(SHARE)/applications)
uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/b3d $(SHARE)/applications/b3d.desktop $(DESTDIR)$(PREFIX)/lib/b3d/b3d $(FONTS:$(UI)/%=$(DESTDIR)$(PREFIX)/lib/b3d/%)
	-rmdir $(DESTDIR)$(PREFIX)/lib/b3d/fonts $(DESTDIR)$(PREFIX)/lib/b3d
	$(if $(DESTDIR),,-update-desktop-database $(SHARE)/applications)

# Windows (MinGW-w64; "zig cc -target x86_64-windows-gnu" works as WINDOWS_CC, too)
WINDOWS_CC ?= x86_64-w64-mingw32-gcc
windows: $(B)/windows/b3d.exe
$(B)/windows/b3d.exe: $(DEP)
	@mkdir -p $(B)/windows/fonts
	@cp $(FONTS) $(B)/windows/fonts/
	$(WINDOWS_CC) $(CFLAGS) $(LANG_FLAGS) -I$(UI) $(SRC) -o $@ -mwindows -Wl,--subsystem,windows -static -lopengl32 -lgdi32 -luser32 -limm32 -lshell32 -lcomdlg32

# Web (Emscripten). Browsers lend no font files, so BIZ UDPGothic (SIL Open Font
# License) are fetched once at build time; the builds next door are asked first.
EMCC ?= emcc
WEB := $(B)/web
WEB_CJK := $(B)/BIZUDPGothic-Regular.ttf
$(B)/BIZUDP%-Regular.ttf:
	@mkdir -p $(B)
	@for d in ../bWord ../bSheet; do test -f $$d/$@ && cp $$d/$@ $@ && break; done; test -f $@ || { curl -fL --retry 3 -o $@.tmp https://raw.githubusercontent.com/google/fonts/main/ofl/bizudp$$(echo $* | tr GM gm)/BIZUDP$*-Regular.ttf && mv $@.tmp $@; }
web: $(WEB)/$(notdir $(CURDIR)).html
$(WEB)/$(notdir $(CURDIR)).html: $(DEP) $(WEB_CJK) Makefile ../pack_web.py $(UI)/examples/index.html
	@mkdir -p $(WEB) $(B)/webfs/fonts
	@cp $(FONTS) $(UI)/fonts/Inter-Regular.ttf $(B)/webfs/fonts/
	@cp $(B)/BIZUDPGothic-Regular.ttf $(B)/webfs/fonts/CJK-Regular.ttf
	$(EMCC) $(CFLAGS) $(LANG_FLAGS) -I$(UI) $(SRC) -o $(WEB)/b3d.js -sUSE_WEBGL2=1 -sFULL_ES3=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4MB \
		-sEXPORTED_FUNCTIONS=_main,_malloc,_free -sEXPORTED_RUNTIME_METHODS=FS --preload-file $(B)/webfs@/
	@sed -e 's/luna-example/b3d/' -e 's/Luna UI/$(APP)/' $(UI)/examples/index.html > $(WEB)/index.html
	python3 ../pack_web.py $@
web-run: web
	@echo "http://localhost:8000/"; cd $(WEB) && python3 -m http.server 8000 --bind 127.0.0.1

# iOS
IOS_MIN ?= 13.0
IOS_FLAGS = $(OPT) -std=gnu11 -DGLES_SILENCE_DEPRECATION $(LANG_FLAGS) -I$(UI) -x objective-c $(SRC) -framework UIKit -framework Foundation -framework CoreFoundation -framework CoreGraphics -framework QuartzCore -framework OpenGLES -framework CoreText
ios ios-sim: $(DEP)
	@mkdir -p $(B)/$@/$(APP).app/fonts
	@$(PLIST) $(PLATFORM)/ios/Info.plist > $(B)/$@/$(APP).app/Info.plist
	@cp $(FONTS) $(B)/$@/$(APP).app/fonts/
	$(if $(filter ios,$@),xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=$(IOS_MIN),xcrun --sdk iphonesimulator clang -mios-simulator-version-min=$(IOS_MIN)) $(IOS_FLAGS) -o $(B)/$@/$(APP).app/$(APP)
	codesign --force --sign "$(or $(IOS_SIGN_IDENTITY),-)" $(B)/$@/$(APP).app

# Android (NDK + SDK): ANDROID_SDK_ROOT, ANDROID_NDK_ROOT
ANDROID_API ?= 24
ANDROID_TARGET_API ?= 34
ANDROID_HOST ?= $(if $(filter Darwin,$(UNAME)),darwin,linux)-x86_64
AND := $(B)/android
android: $(DEP)
	@test -n "$(ANDROID_NDK_ROOT)" -a -n "$(ANDROID_SDK_ROOT)" || { echo 'set ANDROID_SDK_ROOT and ANDROID_NDK_ROOT'; exit 1; }
	@mkdir -p $(AND)/assets/fonts
	@cp $(FONTS) $(AND)/assets/fonts/
	$(ANDROID_NDK_ROOT)/toolchains/llvm/prebuilt/$(ANDROID_HOST)/bin/aarch64-linux-android$(ANDROID_API)-clang $(OPT) -std=gnu11 -fPIC -shared $(LANG_FLAGS) -I$(UI) $(SRC) \
		-o $(AND)/libluna-example.so -landroid -lEGL -lGLESv3 -ldl -llog -lm
	@cp $(PLATFORM)/android/AndroidManifest.xml $(AND)/
	@sed 's|--manifest|-A "$(abspath $(AND)/assets)" --manifest|' $(PLATFORM)/android/build-apk.sh > $(AND)/build-apk.sh
	ANDROID_API=$(ANDROID_API) ANDROID_TARGET_API=$(ANDROID_TARGET_API) ANDROID_ABI=arm64-v8a APP_NAME=$(APP) BUNDLE_ID=$(BUNDLE_ID) \
		LIB_PATH=$(abspath $(AND)/libluna-example.so) OUTPUT_APK=$(abspath $(AND)/$(APP).apk) sh $(AND)/build-apk.sh

# ASan and UBSan are on; the groups run side by side
TEST_CC ?= $(CC)
TESTS := mesh mods files kept small poses broken.1 broken.2 $(addprefix human.,1 2 3 4 5 6 7 8) light gpu nodes.0 nodes.1 film
test: $(B)/unit $(B)/linux/b3d
	@mkdir -p $(B)/test
	@$(MAKE) --no-print-directory -j4 $(TESTS:%=run-%) run-py
run-py: $(B)/unit
	@$(B)/unit py $(abspath $(B)/test) $(B)/linux/b3d
run-%: $(B)/unit
	@$(B)/unit $(basename $*) $(B)/test $(patsubst .%,%,$(suffix $*))
$(B)/unit: test.c $(filter-out b3d.c bpy.py,$(DEP))
	@mkdir -p $(B)
	$(TEST_CC) -I$(UI) -O1 -g1 -std=gnu11 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format-truncation -fsanitize=address,undefined test.c -o $@ -lm -pthread -ldl

clean:
	rm -rf $(B)
