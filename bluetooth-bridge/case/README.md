# Case (build123d)

`case.py` is the parametric source (base tray + lid). Edit the numbers at the top, then run it in a build123d
session (it also builds invisible "ghost" blocks for the parts, used to check for collisions).
`preview.py` sends it to the OCP CAD Viewer in VS Code (`~/venvs/cad/bin/python preview.py`).
Exports: `base.stl`, `lid.stl` (lid in print orientation, top face down), `base.step`, `lid.step` (assembled orientation).

Closed size 81.6 x 46.6 x 21.8 mm (corner radius 4.5). Walls 2.4 mm, floor 2.0, lid 2.0.
Print: 0.2 mm layers, PETG or PLA. Base prints floor-down, lid top-face-down (pillars point up, no overhangs).

## Assembly
Four M2 x 14 self-drilling screws (countersunk) go in from the BOTTOM of the base: up through the floor, the
standoffs and the PCB mounting holes, into 1.8 mm pilot holes in pillars hanging from the lid (about 6 mm of thread).
Nothing shows on the lid face. The screws clamp the PCB between the standoffs and the pillars. A tongue on the lid
centres it in the base. No inserts, no PCB screws.

Openings: USB-C stadium opening 14 x 7 mm (north wall; the top arc reaches into the lid, seam at the wall top; pocket behind it for the wider nice!nano board), OLED window with a 1 mm 45 degree
bevel, encoder bushing hole (7.6 mm) in a 45 degree finger dish (2.5 mm deep, 17 mm across the top; the shaft is short) with a boss that rests on the encoder body, and a pin hole for the reset
switch with a guide tube.

## Assumptions to verify (marked ASSUMED in `case.py`)
* H_INT = 9.0 mm (PCB top to lid underside): 3 mm sockets + 1.6 nice!nano + 3.3 USB-C = 7.9 mm.
* Encoder body top 6.5 mm above the PCB; bushing 7 mm, M7. The knob sits above the lid.
* OLED module underside 2.5 mm above the PCB, 4 mm thick. The top-left pillar is notched around the module corner
  (0.5 mm clearance from the assumed outline).
* Reset switch centre at the midpoint of its pads (61.5, 7.3), 5 mm tall.
* USB-C plug overmold fits a 14 x 7 mm stadium opening (height is a parameter, USB_SLOT_H).
* The M2 screw is a sliding fit in the 3.2 mm PCB holes; the PCB is centred by the 0.4 mm gap to the walls.
