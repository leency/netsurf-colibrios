#!/bin/sh
# Run the IndexedDB polyfill against a localStorage stub under node.
#
# The implementation lives in the polyfill (there is no C for it), so this
# lifts the block straight out of polyfill.js -- no copy to drift.
set -eu
cd "$(dirname "$0")"
node idbtest.js ../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill.js
