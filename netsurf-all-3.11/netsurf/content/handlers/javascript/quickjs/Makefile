#
# NetSurf javascript source file inclusion -- QuickJS, native bindings
#
# Included by javascript/Makefile when NETSURF_USE_QUICKJS is YES.
#
# The bindings are written against the QuickJS-ng API directly: nsgenbind's
# qjs backend turns netsurf.bnd and the .bnd files it includes into C in
# $(OBJROOT)/quickjs, and the qjs_*.c core here gives them realms, wrappers,
# events and the rest. There is no Duktape API anywhere in this build.
#
# QuickJS itself is not compiled here. Its core files are built into
# inst/lib/libquickjs.a by ../../build-quickjs.sh, which owns the target flags;
# frontends/kolibrios/Makefile adds that archive to the link.
#

QJS_DIR := content/handlers/javascript/quickjs

BINDINGS := $(wildcard $(QJS_DIR)/*.bnd)

# The script resources compiled in as C arrays.
define qjs_js_inc
$(OBJROOT)/quickjs/$(1).js.inc: $(QJS_DIR)/$(1).js $(TOOLROOT)/xxd
	$(Q)$(MKDIR) -p $(OBJROOT)/quickjs
	$(VQ)echo "     XXD: $$<"
	$(Q)$(TOOLROOT)/xxd -i $$< $$@.tmp
	$(Q)sed -e 's/content_handlers_javascript_quickjs_$(1)_js/$(1)_js/' $$@.tmp > $$@
endef
$(eval $(call qjs_js_inc,generics))
$(eval $(call qjs_js_inc,polyfill))
$(eval $(call qjs_js_inc,nsk_worker_boot))

# polyfill/<name>.js, the sections polyfill.js runs by name: one array each
# and a table naming them (qjs_exec.c). The directory is a prerequisite so
# that adding or removing a file rebuilds the table. Names: [a-z0-9-].
QJS_SECTIONS := $(basename $(notdir $(wildcard $(QJS_DIR)/polyfill/*.js)))
qjs_sec_var = content_handlers_javascript_quickjs_polyfill_$(subst -,_,$(1))_js

$(OBJROOT)/quickjs/polyfill_sections.inc: $(QJS_DIR)/polyfill \
		$(addprefix $(QJS_DIR)/polyfill/,$(addsuffix .js,$(QJS_SECTIONS))) \
		$(TOOLROOT)/xxd
	$(Q)$(MKDIR) -p $(OBJROOT)/quickjs
	$(VQ)echo "     XXD: $(QJS_DIR)/polyfill/*.js"
	$(Q)rm -f $@.tmp
	$(Q)$(foreach n,$(QJS_SECTIONS),$(TOOLROOT)/xxd -i $(QJS_DIR)/polyfill/$(n).js >> $@.tmp &&) true
	$(Q)echo 'static const struct nsq_section_src nsq_section_srcs[] = {' >> $@.tmp
	$(Q)$(foreach n,$(QJS_SECTIONS),echo '	{ "$(n)", $(call qjs_sec_var,$(n)), &$(call qjs_sec_var,$(n))_len },' >> $@.tmp &&) true
	$(Q)echo '};' >> $@.tmp
	$(Q)mv -f $@.tmp $@

$(QJS_DIR)/qjs_exec.c: \
	$(OBJROOT)/quickjs/binding.h \
	$(OBJROOT)/quickjs/generics.js.inc \
	$(OBJROOT)/quickjs/polyfill.js.inc \
	$(OBJROOT)/quickjs/polyfill_sections.inc

$(QJS_DIR)/nsk_worker.c: $(OBJROOT)/quickjs/nsk_worker_boot.js.inc

# Every core file sees the generated class table through qjs.h.
$(addprefix $(QJS_DIR)/,qjs_core.c qjs_dom.c qjs_events.c qjs_lists.c \
	qjs_window.c qjs_named.c qjs_ce.c qjs_modules.c qjs_prof.c): \
	$(OBJROOT)/quickjs/binding.h

# ensure genbind generates debugging files
GBFLAGS+=-D

$(OBJROOT)/quickjs/binding.h $(OBJROOT)/quickjs/Makefile: $(QJS_DIR)/netsurf.bnd $(BINDINGS)
	$(Q)$(MKDIR) -p $(OBJROOT)/quickjs
	$(VQ)echo " GENBIND: $<"
	$(Q)nsgenbind $(GBFLAGS) -I content/handlers/javascript/WebIDL $< $(OBJROOT)/quickjs

ifeq ($(filter $(MAKECMDGOALS),clean test coverage),)
-include $(OBJROOT)/quickjs/Makefile
endif

S_JAVASCRIPT_BINDING:=$(addprefix $(OBJROOT)/quickjs/,$(NSGENBIND_SOURCES))

$(S_JAVASCRIPT_BINDING): $(BINDINGS) $(QJS_DIR)/qjs.h $(QJS_DIR)/qjs_dom.h

S_JAVASCRIPT += content.c webstorage.c htmlserialise.c \
	quickjs/qjs_core.c quickjs/qjs_dom.c quickjs/qjs_events.c \
	quickjs/qjs_exec.c quickjs/qjs_lists.c quickjs/qjs_window.c \
	quickjs/qjs_named.c quickjs/qjs_ce.c quickjs/qjs_modules.c \
	quickjs/qjs_prof.c quickjs/js_wasm.c \
	quickjs/nsk_boxmetrics.c quickjs/nsk_range.c quickjs/nsk_forms.c \
	quickjs/nsk_zlib.c quickjs/nsk_audio.c quickjs/nsk_jsfix.c \
	quickjs/nsk_worker.c

NSK_QJS := $(abspath $(CURDIR)/../../quickjs-ng)
CFLAGS += -I$(NSK_QJS)

# wasm3 for the WebAssembly binding (js_wasm.c). Vendored next to quickjs-ng;
# the library itself comes from build-wasm3.sh as inst/lib/libwasm3.a.
NSK_WASM3 := $(abspath $(CURDIR)/../../wasm3/source)
CFLAGS += -I$(NSK_WASM3)
