#!/bin/bash
# Gate for the Safe C++ demos: every good/ file must compile under -fsafe-cxx,
# every bad/ file must be refused. fp/ files are known false positives (or
# gaps) and are only reported. Prints each file's first error.
cd "$(dirname "$0")"
# safec++ comes from https://github.com/safe-c-project/safe-c (brew install
# safe-c-project/tap/safe-c); set SAFE_CXX to use another build.
CXX=${SAFE_CXX:-safec++}
SAFE="-std=c++20 -fsafe-cxx -w -I../include"
# A bare clang++ on macOS needs the SDK (safec++ adds it itself).
if command -v xcrun >/dev/null; then
  S=$(xcrun --show-sdk-path)
  SAFE="$SAFE -isysroot $S -isystem $S/usr/include/c++/v1"
fi
fail=0
for f in good/*.cpp bad/*.cpp fp/*.cpp; do
  out=$($CXX $SAFE -fsyntax-only "$f" 2>&1); rc=$?
  first=$(grep -m1 " error: " <<<"$out" | sed 's/ is not allowed in Safe C++.*/ .../')
  case "$f" in
    good/*) [ $rc -eq 0 ] && echo "PASS accepted  $f" || { echo "FAIL refused   $f: $first"; fail=1; } ;;
    bad/*)  [ $rc -ne 0 ] && echo "PASS refused   $f: $first" || { echo "FAIL accepted  $f"; fail=1; } ;;
    fp/*)   [ $rc -ne 0 ] && echo "info refused   $f: $first" || echo "info accepted  $f" ;;
  esac
done
exit $fail
