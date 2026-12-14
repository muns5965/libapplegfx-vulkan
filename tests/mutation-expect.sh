#!/bin/sh
# Mutation / known-difference harness for meson `should_fail : true` rows.
#
# meson's should_fail treats EVERY non-zero exit (SIGSEGV, abort, sanitizer stop, missing fixture, driver error ...) as an "expected fail", so a mutation row could "pass" without
# the intended check ever firing. This wrapper makes a row an expected failure ONLY when the wrapped program
#   - exits with exactly the expected status (default 1, i.e. the test's own CHECK/FAIL path), AND
#   - printed every expected pattern (grep -E, one -e per pattern) on stdout/stderr.
# Result mapping (meson sees the wrapper's status; should_fail inverts it):
#   intended detection            -> wrapper exits 1  -> meson EXPECTEDFAIL
#   exit 0 (mutation undetected)  -> wrapper exits 0  -> meson UNEXPECTEDPASS = FAIL
#   anything else (signal 128+n, abort, 77 skip, other status, wrong/missing message)
#                                 -> wrapper exits 0  -> meson UNEXPECTEDPASS = FAIL, with a "MUTATION-HARNESS:" line saying why.
# Usage: mutation-expect.sh [-x EXPECTED_STATUS] -e REGEX [-e REGEX ...] -- program [args...]
want=1; pats=
while [ $# -gt 0 ]; do
  case "$1" in
    -x) want=$2; shift 2 ;;
    -e) pats="$pats
$2"; shift 2 ;;
    --) shift; break ;;
    *) echo "MUTATION-HARNESS: bad usage: $1" >&2; exit 0 ;;
  esac
done
[ -n "$pats" ] && [ $# -gt 0 ] || { echo "MUTATION-HARNESS: need at least one -e pattern and a program" >&2; exit 0; }
out=$(mktemp "${TMPDIR:-/tmp}/mutexp.XXXXXX") || exit 0
trap 'rm -f "$out"' EXIT
"$@" >"$out" 2>&1
rc=$?
cat "$out"
if [ "$rc" -eq 0 ]; then
  echo "MUTATION-HARNESS: NOT DETECTED: the program exited 0 (mutation / known difference no longer fails)"; exit 0
fi
if [ "$rc" -ne "$want" ]; then
  if [ "$rc" -ge 128 ]; then why="killed by signal $((rc - 128)) (crash / abort / sanitizer), not a test assertion"; else why="exit status $rc (expected $want; 77 = skip / setup problem)"; fi
  echo "MUTATION-HARNESS: NOT THE INTENDED DETECTION: $why"; exit 0
fi
oldifs=$IFS; IFS='
'
for p in $pats; do
  [ -n "$p" ] || continue
  if ! grep -Eq -e "$p" "$out"; then IFS=$oldifs; echo "MUTATION-HARNESS: NOT THE INTENDED DETECTION: exit $rc but the expected message /$p/ was not printed"; exit 0; fi
done
IFS=$oldifs
echo "MUTATION-HARNESS: intended detection (exit $rc, all expected messages present)"
exit 1
