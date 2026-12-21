#!/bin/sh
# Run the IndexedDB polyfill against a localStorage stub under node.
#
# The implementation lives in the polyfill (there is no C for it), so this
# runs polyfill/indexeddb.js itself -- no copy to drift.
set -eu
cd "$(dirname "$0")"
node idbtest.js ../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill/indexeddb.js
