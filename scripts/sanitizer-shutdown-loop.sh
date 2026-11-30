#!/bin/sh
# Repeat shutdown / hang / lost / async-build test scenarios under ASAN or TSAN (host, lavapipe).
# usage: scripts/sanitizer-shutdown-loop.sh <asan|tsan> <builddir> <count> [binary[:LAGFX_TEST_ONLY-substring] ...]
#   default scenarios: sync-guard-unit (device free: blocked queue / lost / released / plain), the async-build shutdown / bound / abandon subtests.
# Logs go to a private mktemp dir (kept only for failing runs). One summary line per scenario:
#   runs, nonzero exits (not counting TSAN's exit 66 when every report is inside the Vulkan ICD), reports that have a lagfx frame in one of the two ACCESS stacks, ICD-only reports.
# ICD-only TSAN reports: lavapipe's own queue thread destroys a fence/mutex that a rasterizer thread touched last (frames only in libvulkan_lvp.so, no lagfx frame): third-party, not ours.
# ASAN runs with detect_leaks=0: the tests leak on purpose after an injected hang.
set -u
KIND=${1:?asan|tsan}; BD=${2:?builddir}; N=${3:-200}; shift 3 2>/dev/null || shift $#
SC=${*:-"sync-guard-unit arm64-pipe-async-unit:shutdown_during_build arm64-pipe-async-bound-unit:shutdown_clears arm64-pipe-async-bound-unit:forced_sync_orphan arm64-pipe-async-bound-unit:take_abandon pipeline-async-unit"}
OUT=$(mktemp -d "${TMPDIR:-/tmp}/lagfx-san-XXXXXX")
export VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}
export ASAN_OPTIONS="detect_leaks=0:abort_on_error=0:handle_segv=1"
export TSAN_OPTIONS="halt_on_error=0:history_size=4"
echo "logs: $OUT"
# prints "<reports_with_lagfx_in_access_stacks> <icd_only_reports>" for one log
classify() {
  awk '
    function flush() { if (inrep) { if (acc ~ /lagfx_|\/tests\/|\.\.\/src\/(vulkan|protocol|handlers|dispatchers|common|memory|translate|air2spirv|shaders|display|device)/) own++; else icd++ } inrep=0; acc=""; stop=0 }
    /^(==[0-9]+==ERROR: AddressSanitizer|WARNING: ThreadSanitizer)/ { flush(); inrep=1; if ($0 ~ /AddressSanitizer/) { own++; inrep=0 } next }
    inrep && /^  (Location is|Mutex M|Thread T|Thread )/ { stop=1 }
    inrep && !stop { acc = acc $0 "\n" }
    END { flush(); print own+0, icd+0 }' "$1"
}
for sc in $SC; do
  t=${sc%%:*}; only=""; case "$sc" in *:*) only=${sc#*:};; esac
  bad=0; own=0; icd=0; i=0
  while [ $i -lt "$N" ]; do
    i=$((i+1)); f="$OUT/$t.${only:-all}.$i.log"
    LAGFX_TEST_ONLY="$only" timeout 300 "$BD/tests/$t" >"$f" 2>&1; rc=$?
    set -- $(classify "$f"); o=$1; c=$2
    own=$((own+o)); icd=$((icd+c))
    fail=0
    [ "$o" -gt 0 ] && fail=1
    if [ $rc -ne 0 ] && [ $rc -ne 77 ]; then
      if [ "$KIND" = tsan ] && [ $rc -eq 66 ] && [ "$o" -eq 0 ] && [ "$c" -gt 0 ]; then :; else fail=1; fi
    fi
    if [ $fail -eq 1 ]; then
      bad=$((bad+1))
      { echo "--- FAILED run $i of $sc: rc=$rc, lagfx-frame reports=$o, icd-only reports=$c (log kept: $f); last lines that are not sanitizer report text:"; grep -vE '^(  |==|WARNING: ThreadSanitizer|SUMMARY|$)' "$f" | tail -12; echo "---"; } >&2
    else rm -f "$f"; fi
  done
  echo "$KIND $sc runs=$N nonzero=$bad reports_with_lagfx_frames=$own icd_only_reports=$icd"
done
