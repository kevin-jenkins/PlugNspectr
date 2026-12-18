#!/bin/sh
# Fails if the public source names an issue in the private backlog: a
# "biltroy-bench-backlog" link (whole or wrapped), "backlog #12", "issue 12",
# "GH-12" or a bare "#12". Outside readers can't open them, so a comment gives
# the reason itself instead. A bare number is matched up to five digits, so a
# colour such as #283037 passes.
# The pre-push hook runs it before the suites; it runs from any folder.

# The folders and files it covers. Within tools/ it skips doctest.h, whose
# references are doctest's own, and this script, whose examples would match.
paths="BiltroyScope PlugNspectrPost PlugNspectrPre packaging tools CMakeLists.txt *.cmake :!tools/tests/doctest.h :!tools/check-public-refs.sh"

pattern='biltroy-bench-|backlog ?#?[0-9]|[Ii]ssue #?[0-9]|GH-[0-9]|(^|[^0-9A-Za-z&])#[0-9]{1,5}([^0-9A-Za-z]|$)'

root="$(git rev-parse --show-toplevel)" || { echo "[refs] Not in a git checkout." >&2; exit 2; }
cd "$root" || exit 2

# shellcheck disable=SC2086
found="$(git grep -n -I -E "$pattern" -- $paths)"
status=$?
# git grep: 0 found, 1 none, anything else an error, which mustn't pass.
if [ "$status" -eq 1 ]; then
  echo "[refs] No backlog references in the public source."
  exit 0
fi
if [ "$status" -eq 0 ]; then
  echo "$found" >&2
  echo "[refs] The lines above cite the private backlog; say the reason instead." >&2
  exit 1
fi
echo "[refs] git grep failed (exit $status)." >&2
exit 2
