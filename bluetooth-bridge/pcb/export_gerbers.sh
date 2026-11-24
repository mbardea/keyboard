#!/bin/sh
# Export gerbers + drill files and zip them for JLCPCB (flat zip, KiCad file names).
set -e
cd "$(dirname "$0")"
rm -rf gerbers bridge_gerbers.zip
mkdir gerbers
kicad-cli pcb export gerbers --layers F.Cu,B.Cu,F.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts -o gerbers/ bridge.kicad_pcb
kicad-cli pcb export drill --format excellon --excellon-separate-th -o gerbers/ bridge.kicad_pcb
(cd gerbers && zip -q ../bridge_gerbers.zip *)
echo "wrote pcb/bridge_gerbers.zip"
