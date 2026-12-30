#!/bin/sh
# Copies the system shared libraries this package links against into vendor/lib/ with the
# plain names the linker looks up. They are not committed: the built binary loads the
# system libraries themselves at run time.
set -eu
dir="$(cd "$(dirname "$0")/.." && pwd)/vendor/lib"
mkdir -p "$dir"
copy() {
  for cand in "/usr/lib/x86_64-linux-gnu/$1" "/usr/lib/$1" "/lib/x86_64-linux-gnu/$1" "/usr/lib/aarch64-linux-gnu/$1"; do
    if [ -f "$cand" ]; then cp -f "$cand" "$dir/$2"; echo "vendored $2 <- $cand"; return 0; fi
  done
  echo "missing $1 (install its package, e.g. libjxl0.11 libpoppler-glib8t64 libcairo2)" >&2
  return 1
}
copy libjxl.so.0.11 libjxl.so
copy libpoppler-glib.so.8 libpoppler_glib.so
copy libcairo.so.2 libcairo.so
echo "vendor/lib ready in $dir"
