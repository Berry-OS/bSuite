OBJCOPY ?= objcopy
CFLAGS ?= -Os
# The engines compute; only the windows are built for size.
ENGINE_CFLAGS ?= -O2
OUT ?= build/bsuite
# Compression, pictures and fonts: one copy for all apps, which only see its declarations (BSUITE_SHARED).
LIB := $(OUT)/common/lib.o
BSUITE := bsuite
GLFW_CFLAGS ?= $(shell pkg-config --cflags glfw3)
GLFW_LIBS ?= $(shell pkg-config --libs glfw3)
# scene.c has the engine of bCad in it, so these two are linked as one and share it.
SOURCES := $(filter-out %/test.c bCad/cad.c,$(foreach app,$(APPS),$(wildcard $(app)/*.c)))
OBJECTS := $(patsubst %.c,$(OUT)/%.o,$(SOURCES)) $(OUT)/bsuite.o $(LIB)
# One table for all apps; luna-ui is in here only once.
LANG_CSV := $(wildcard $(APPS:%=%/lang.csv))
LANG_OUT := $(OUT)/lang.h
include luna-ui/lang/lang.mk
$(OBJECTS): $(LANG_HEADER)
SUITE_FLAGS = -std=gnu11 $(LANG_FLAGS) -Iluna-ui -IbPdf/thirdparty $(GLFW_CFLAGS) -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables
# bSheet accesses the glyph atlas directly, so its translation unit owns Luna UI.
$(OUT)/bSheet/main.o: UI_FLAGS := -DLUNA_UI_EXPORT_INTERNALS -DLUNA_UI_NANOSVG -DSTBTT_STATIC -DSTB_IMAGE_STATIC -DSTB_IMAGE_WRITE_STATIC
UI_FLAGS := -DLUNA_UI_SHARED_CLIENT
$(OUT)/bCad/bcad.o: UI_FLAGS += -Dluna_app_config=bCad_config
ENGINES := common/lib b3D/scene bDesign/bd_core bEpub/book bIllust/doc bIllust/draw bIllust/file bPdf/bpdf_core bPhoto/photo bPre/pre bSheet/sheet bWord/word
$(ENGINES:%=$(OUT)/%.o): OPT_FLAGS := $(ENGINE_CFLAGS)
$(OUT)/%.o: %.c multicall.mk
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(OPT_FLAGS) $(SUITE_FLAGS) $(if $(filter bsuite.c,$<),,$(UI_FLAGS) -DBSUITE_SHARED -DLUNA_UI_TEXT_CAP=4096 -Dmain=$(firstword $(subst /, ,$<))_main) -MMD -MP -c $< -o $@
UNITS := $(filter-out bCad,$(APPS))
$(BSUITE): $(OUT)/bsuite.o $(LIB) $(UNITS:%=$(OUT)/%.o)
	$(CC) $(LDFLAGS) -Wl,--gc-sections -o $@ $^ $(GLFW_LIBS) -lGL -lm -pthread -ldl
-include $(OBJECTS:.o=.d)

# Keep each editor's private engine symbols local (e.g. doc_open and buf_add).
define app_object
$(OUT)/$(1).o: $(filter $(addsuffix /%,$(2:%=$(OUT)/%)),$(OBJECTS))
	$(LD) -r -o $$@ $$^
	$(if $(filter-out bSheet,$(1)),$(OBJCOPY) $(2:%=--keep-global-symbol=%_main) $$@)
endef
$(foreach app,$(UNITS),$(eval $(call app_object,$(app),$(if $(filter b3D,$(app)),b3D bCad,$(app)))))

.PHONY: multicall check-bsuite install-bsuite clean-bsuite
multicall: $(BSUITE)
check-bsuite: bsuite
	@test "$$(./bsuite --list | paste -sd ' ')" = "$(APPS)"
	@set -e; for app in $(APPS); do \
	  if test "$$app" = bPdf; then ./bsuite bpdf list; else ./bsuite "$$app" --help; fi >/dev/null; \
	done
	@./bsuite unknown >/dev/null 2>&1; test $$? = 2

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
install-bsuite: bsuite
	install -Dm755 bsuite $(DESTDIR)$(BINDIR)/bsuite
	install -d $(DESTDIR)$(DATADIR)/applications $(DESTDIR)$(DATADIR)/bdesign/data $(DESTDIR)$(DATADIR)/fonts/luna
	install -m644 bDesign/data/* $(DESTDIR)$(DATADIR)/bdesign/data/
	install -m644 luna-ui/fonts/LunaSymbols-*.otf luna-ui/fonts/Inter-Regular.ttf luna-ui/fonts/Manrope-Regular.ttf $(DESTDIR)$(DATADIR)/fonts/luna/
	@set -e; for app in $(APPS); do \
	  cmd=$$(echo "$$app" | tr A-Z a-z); \
	  ln -sfn bsuite "$(DESTDIR)$(BINDIR)/$$cmd"; \
	  ln -sfn bsuite "$(DESTDIR)$(BINDIR)/$$app"; \
	done
	install -m644 platform/linux/*.desktop "$(DESTDIR)$(DATADIR)/applications/"
	install -Dm644 platform/linux/bsuite.xml "$(DESTDIR)$(DATADIR)/mime/packages/bsuite.xml"
	install -d "$(DESTDIR)$(DATADIR)/templates"
	install -m644 platform/linux/templates/* "$(DESTDIR)$(DATADIR)/templates/"
ifeq ($(DESTDIR),)
	update-mime-database "$(DATADIR)/mime"
	update-desktop-database "$(DATADIR)/applications"
endif

.PHONY: check-desktop
check-desktop:
	desktop-file-validate platform/linux/*.desktop
	@set -eu; root=$$(mktemp -d); trap 'rm -rf "$$root"' EXIT; \
	  install -Dm644 platform/linux/bsuite.xml "$$root/mime/packages/bsuite.xml"; \
	  XDG_DATA_DIRS="$$root:/usr/share" update-mime-database "$$root/mime"; \
	  mkdir "$$root/applications"; cp platform/linux/*.desktop "$$root/applications/"; \
	  update-desktop-database "$$root/applications"; \
	  for app in $(APPS); do \
	    cmd=$$(echo "$$app" | tr A-Z a-z); \
	    grep -Fxq "Exec=$$cmd %f" "$$root/applications/$$cmd.desktop"; \
	    grep -Fq "$$cmd.desktop;" "$$root/applications/mimeinfo.cache"; \
	  done; \
	  grep -Fq 'application/x-bsuite-bdesign:*.bdesign' "$$root/mime/globs2"; \
	  grep -Fq 'application/x-bsuite-bcad:*.bcad' "$$root/mime/globs2"; \
	  grep -Fq 'application/x-bsuite-b3d:*.b3d' "$$root/mime/globs2"; \
	  grep -Fq 'image/x-bsuite-bphoto:*.bph' "$$root/mime/globs2"; \
	  while read -r app type ext; do \
	    grep -Fhq "$$type:*.$$ext" "$$root/mime/globs2" /usr/share/mime/globs2 && \
	    grep "^$$type=" "$$root/applications/mimeinfo.cache" | grep -Fq "$$app.desktop" || \
	      { echo "$$app does not open .$$ext ($$type)" >&2; exit 1; }; \
	  done < platform/linux/associations.txt

clean: clean-bsuite
clean-bsuite:
	rm -rf $(OUT) bsuite
	rm -rf build/web/bSuite.html build/web/bSuite.html.tmp build/web/fonts

VERSION ?= $(shell TZ=Asia/Tokyo date +%Y%m%d)
DIST := bsuite-$(VERSION)
DISTFILES := README.md Makefile multicall.mk bsuite.c $(LANG_CSV) bsuite.spec _make-release.sh install.sh common platform pack_web.py pack_suite.py $(foreach app,$(APPS),$(wildcard $(app)/*.c $(app)/*.h $(app)/*.md $(app)/*.html $(app)/*.sh $(app)/*.py) $(app)/Makefile) bPdf/thirdparty bDesign/data luna-ui

.PHONY: dist-src rpm srpm
dist-src:
	tar --exclude=.git --exclude=build --transform='s,^,$(DIST)/,' -cf $(DIST).tar $(DISTFILES)

# exFAT cannot represent RPM buildroot symlinks. Stage on a POSIX filesystem.
rpm srpm: dist-src
	@set -eu; top=$$(mktemp -d /tmp/bsuite-rpm.XXXXXXXX); \
	trap 'rm -rf "$$top"' EXIT; \
	rpmbuild $(if $(filter rpm,$@),-bb,-bs) --define "_topdir $$top" --define "_sourcedir $(CURDIR)" \
	  --define "build_date $(VERSION)" bsuite.spec; \
	cp $(if $(filter rpm,$@),"$$top"/RPMS/*/*.rpm,"$$top"/SRPMS/*.rpm) .

# Embeddable multicall entry point, with the same editor objects as bsuite.
.PHONY: libbsuite
libbsuite: $(OUT)/libbsuite.a
$(OUT)/dispatch.o: bsuite.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -DBSUITE_LIBRARY -c $< -o $@
$(OUT)/libbsuite.a: $(OUT)/dispatch.o $(LIB) $(UNITS:%=$(OUT)/%.o)
	$(AR) rcs $@ $^
