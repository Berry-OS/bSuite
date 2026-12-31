APPS := b3D bCad bDesign bEpub bIllust bPdf bPhoto bPre bSheet bWord
TARGETS := linux macos windows web ios android test clean

.PHONY: all native $(APPS) $(TARGETS)
all native: $(APPS)

# Use an activated SDK or the local emsdk installation.
EMCC ?= $(or $(shell command -v emcc),$(wildcard $(HOME)/image/emsdk/upstream/emscripten/emcc),emcc)
export EMCC
.PHONY: wasm
wasm: web

.PHONY: html wasm-suite
html wasm-suite: build/web/bSuite.html

build/web/bSuite.html: web pack_suite.py platform/web/launcher.html platform/FONTS.txt
	python3 pack_suite.py $@ $(APPS)

.PHONY: web-server
web-server: web pack_suite.py platform/web/launcher.html
	python3 pack_suite.py --server build/server/bSuite.html $(APPS)

# Release packages in dist/: all of them, or one kind. The script runs make itself, with JOBS jobs.
.PHONY: dist dist-linux dist-windows dist-macos dist-html
dist dist-linux dist-windows dist-macos dist-html:
	env -u MAKEFLAGS -u MFLAGS -u MAKELEVEL ./_make-release.sh $(patsubst dist-%,--%,$(filter-out dist,$@))

$(APPS):
	$(MAKE) -C $@ native

# Give each app its own target so make -j can schedule the builds.
define suite_target
.PHONY: $(addsuffix -$(1),$(APPS))
$(1): $(addsuffix -$(1),$(APPS))
$(addsuffix -$(1),$(APPS)):
	$$(MAKE) -C $$(@:-$(1)=) $(1)
endef

$(foreach target,$(TARGETS),$(eval $(call suite_target,$(target))))
include multicall.mk
