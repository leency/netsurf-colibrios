/*
 * WebAssembly JS API over wasm3 (QuickJS engine build only).
 * Installs the WebAssembly global into a QuickJS context.
 */

#ifndef NETSURF_JS_WASM_H
#define NETSURF_JS_WASM_H

#include "quickjs.h"

void nsk_wasm_install(JSContext *ctx);

#endif
