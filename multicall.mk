OBJCOPY ?= objcopy
CFLAGS ?= -Os
SUITE_CATS ?= $(firstword $(wildcard ./cats ../luna-shell/luna-apps/cats ../../luna-shell/luna-apps/cats $(HOME)/Dropbox/_Works/特許/QRVN/qfkey/apps/luna-shell/luna-apps/cats))
OUT := build/bsuite
SOURCES := $(filter-out %/test.c,$(foreach app,$(APPS),$(wildcard $(app)/*.c)))
OBJECTS := $(patsubst %.c,$(OUT)/%.o,$(SOURCES)) $(OUT)/bsuite.o
SUITE_FLAGS = -std=gnu11 -Iluna-ui -I$(SUITE_CATS)/.. $(shell pkg-config --cflags glfw3) -ffunction-sections -fdata-sections
# bSheet accesses the glyph atlas directly, so its translation unit owns Luna UI.
$(OUT)/bSheet/main.o: UI_FLAGS := -DLUNA_UI_EXPORT_INTERNALS -DLUNA_UI_NANOSVG
UI_FLAGS := -DLUNA_UI_SHARED_CLIENT
$(OUT)/%.o: %.c multicall.mk
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SUITE_FLAGS) $(if $(filter bsuite.c,$<),,$(UI_FLAGS) -DLUNA_UI_TEXT_CAP=4096 -Dmain=$(firstword $(subst /, ,$<))_main) -MMD -MP -c $< -o $@
bsuite: $(OUT)/bsuite.o $(APPS:%=$(OUT)/%.o)
	$(CC) $(LDFLAGS) -Wl,--gc-sections -o $@ $^ $(shell pkg-config --libs glfw3) -lGL -lm -pthread -ldl
-include $(OBJECTS:.o=.d)

# Keep each editor's private engine symbols local (e.g. doc_open and buf_add).
define app_object
$(OUT)/$(1).o: $(filter $(OUT)/$(1)/%,$(OBJECTS))
	$(LD) -r -o $$@ $$^
	$(if $(filter-out bSheet,$(1)),$(OBJCOPY) --keep-global-symbol=$(1)_main $$@)
endef
$(foreach app,$(APPS),$(eval $(call app_object,$(app))))

.PHONY: multicall check-bsuite install-bsuite clean-bsuite
multicall: bsuite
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
	  grep -Fq 'image/x-bsuite-bphoto:*.bph' "$$root/mime/globs2"

clean: clean-bsuite
clean-bsuite:
	rm -rf $(OUT) bsuite
	rm -f build/web/bSuite.html build/web/bSuite.html.tmp

VERSION ?= $(shell TZ=Asia/Tokyo date +%Y%m%d)
DIST := bsuite-$(VERSION)
DISTFILES := README.md Makefile multicall.mk bsuite.c bsuite.spec platform/linux platform/web pack_web.py pack_suite.py $(foreach app,$(APPS),$(wildcard $(app)/*.c $(app)/*.h $(app)/*.md $(app)/*.html $(app)/*.sh) $(app)/Makefile) bDesign/data luna-ui

.PHONY: dist-src rpm srpm
dist-src:
	@test -f "$(SUITE_CATS)/cats_pdf.h" || { echo "Set SUITE_CATS to the directory containing cats_pdf.h"; exit 1; }
	tar --exclude=.git --exclude=build --transform='s,^,$(DIST)/,' -cf $(DIST).tar $(DISTFILES) -C "$(SUITE_CATS)/.." cats

# exFAT cannot represent RPM buildroot symlinks. Stage on a POSIX filesystem.
rpm srpm: dist-src
	@set -eu; top=$$(mktemp -d /tmp/bsuite-rpm.XXXXXXXX); \
	trap 'rm -rf "$$top"' EXIT; \
	rpmbuild $(if $(filter rpm,$@),-bb,-bs) --define "_topdir $$top" --define "_sourcedir $(CURDIR)" \
	  --define "build_date $(VERSION)" bsuite.spec; \
	cp $(if $(filter rpm,$@),"$$top"/RPMS/*/*.rpm,"$$top"/SRPMS/*.rpm) .
