#!/bin/sh
# Simple smoke test: check whether iipsrv can be executed in CGI mode.

# Run from the tests build directory; the binary lives in ../src.
TMPROOT="${TMPDIR:-/tmp}"
while [ "${TMPROOT%/}" != "$TMPROOT" ]; do TMPROOT="${TMPROOT%/}"; done
[ -n "$TMPROOT" ] || TMPROOT="/tmp"
LOGFILE=$(mktemp "${TMPROOT}/iipsrv-test-XXXXXX") || exit 1
trap 'rm -f "$LOGFILE"' EXIT HUP INT TERM

LOGFILE="$LOGFILE" ../src/iipsrv.fcgi < /dev/null

# Check whether startup header exists in log file.
grep -q 'IIPImage' "$LOGFILE"
