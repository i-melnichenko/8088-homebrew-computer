#!/bin/sh
# check.sh PROJECT REPORT
# ERC and DRC of PROJECT.kicad_sch and PROJECT.kicad_pcb. Writes REPORT-erc.rpt and
# REPORT-drc.rpt with the warnings, fails on errors.
set -eu
status=0
check() {
    report=$1
    shift
    "$@" --severity-error --severity-warning --output "$report" > /dev/null
    if ! "$@" --severity-error --exit-code-violations --output /tmp/errors.rpt > /dev/null; then
        cat /tmp/errors.rpt
        status=1
    fi
    echo "$report: $(grep -c '; error$' "$report" || true) errors, $(grep -c '; warning$' "$report" || true) warnings"
}
check "$2-erc.rpt" kicad-cli sch erc "$1.kicad_sch"
check "$2-drc.rpt" kicad-cli pcb drc --refill-zones --schematic-parity "$1.kicad_pcb"
exit $status
