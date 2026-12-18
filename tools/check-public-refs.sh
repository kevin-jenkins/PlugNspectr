#!/bin/sh
# Fails if the public source names an issue in the private backlog: a
# "biltroy-bench-backlog" link, or a bare "#123". Outside readers can't open
# either, so a comment gives the reason itself instead. A colour is written
# as 0x... or with letters in it, which this doesn't match.
# Run from the repo root; the pre-push hook runs it before the suites.

# The folders and files it covers.
paths="BiltroyScope PlugNspectrPost PlugNspectrPre packaging CMakeLists.txt *.cmake"

pattern='biltroy-bench-backlog|(^|[^0-9A-Za-z&])#[0-9]+([^0-9A-Za-z]|$)'

# shellcheck disable=SC2086
found="$(git grep -n -I -E "$pattern" -- $paths)"
if [ -n "$found" ]; then
  echo "$found" >&2
  echo "[refs] The lines above cite the private backlog; say the reason instead." >&2
  exit 1
fi
echo "[refs] No backlog references in the public source."
exit 0
