#!/bin/sh
# gerbers.sh BOARD.kicad_pcb OUTPUT.zip
# Gerbers and drill files for the fabricator.
set -eu
board=$1
output=$PWD/$2
folder=$(mktemp -d)
inner=$(awk -F'"' '/^[[:space:]]*\([0-9]+ "In[0-9]+\.Cu"/ { printf "%s,", $2 }' "$board")
layers=F.Cu,${inner}B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts

# DRC refills zones in memory. Refill again when plotting from the saved PCB.
# --board-plot-params would override --layers with the last GUI selection.
set -- --check-zones --layers "$layers" --output "$folder/"
if grep -Fq '(usegerberextensions no)' "$board"; then set -- "$@" --no-protel-ext; fi
if grep -Fq '(subtractmaskfromsilk yes)' "$board"; then set -- "$@" --subtract-soldermask; fi
kicad-cli pcb export gerbers "$@" "$board"
kicad-cli pcb export drill --excellon-separate-th --excellon-oval-format route --output "$folder/" "$board"

# KiCad names each layer <board>-<layer> with a .gbr or Protel extension.
for layer in $(printf '%s' "$layers" | tr '.,' '_ '); do
    set -- "$folder"/*-"$layer".*
    if [ ! -s "$1" ]; then
        echo "Missing or empty Gerber layer $layer for $board" >&2
        exit 1
    fi
done
rm -f "$output"
cd "$folder"
zip -qX "$output" ./*
