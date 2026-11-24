"""BLE keyboard bridge case (build123d). Two printed parts: base tray + lid.

Assembly: M2 self-drilling screws go in from the BOTTOM of the base, up through the floor and standoffs and the
PCB mounting holes, into pilot holes in pillars hanging from the lid. Nothing shows on the lid face, and the
screws also clamp the PCB between the standoffs and the pillars.

Frame: X east, Y north, origin = PCB bottom-left corner, Z up from the underside of the base.
pcb(x, y) converts KiCad board coordinates (origin top-left, y down) to this frame.
Every number marked ASSUMED is a guess to verify against the real parts.
"""
from build123d import *

# ---- PCB (from pcb/bridge.kicad_pcb)
PCB_W, PCB_H, PCB_T = 76.0, 41.0, 1.6
HOLES = [(3.5, 3.5), (72.5, 3.5), (3.5, 37.5), (72.5, 37.5)]      # mounting holes, 3.2 mm, KiCad coords
USB_X = 43.0                                                       # nice!nano centre line
OLED_MODULE = (5.35, 5.0, 32.65, 33.8)                             # OLED module outline (KiCad coords)
OLED_WIN = (8.0, 12.5, 30.0, 23.5)                                 # glass window (x0,y0,x1,y1) KiCad coords
ENC_XY = (64.0, 22.0)                                              # EC11 shaft
RESET_XY = (61.5, 7.3)                                             # midpoint of the reset pads (ASSUMED switch centre)

# ---- case parameters
CLR = 0.4            # gap between PCB edge and wall
WALL = 2.4
FLOOR = 2.0
STANDOFF = 4.0       # PCB underside above the floor (pin tails + margin)
LID_T = 2.0
H_INT = 9.0          # PCB top to lid underside. ASSUMED: nice!nano on 3 mm sockets, USB-C top ~ +7.9
TONGUE_H, TONGUE_T, TONGUE_CLR = 3.0, 1.4, 0.2
CORNER_R = 4.5       # outer corner radius
ENC_BODY_H = 6.5     # ASSUMED: EC11 body top above PCB top (verify)
ENC_HOLE_D = 7.6     # M7 bushing + clearance
ENC_BOSS_D = 12.0
DISH_DEPTH = 2.5     # finger dish around the encoder hole (shaft is short); 45 degree walls print without support
DISH_FLOOR_D = 12.0  # = boss OD, so the floor is only a 2.2 mm ring
DISH_SKIRT_D = 19.0  # solid pad under the dish
DISH_FLOOR_T = 1.6
OLED_WIN_PAD = 0.4
WIN_CHAMFER = 1.0    # 45 degree bevel around the OLED window (visible side)
RESET_HOLE_D = 2.2   # pin poke
RESET_BTN_H = 5.0    # ASSUMED reset switch height above PCB (verify)
RESET_TUBE_D = 5.0
USB_SLOT_W, USB_SLOT_H = 14.0, 7.0   # stadium opening, plug overmold ~12 x 6.5; the top arc reaches into the lid
NANO_W, NANO_OVERHANG = 18.2, 1.5   # nice!nano board width; how far it overhangs the PCB north edge
SOCKET_H, NANO_T, USB_H = 3.0, 1.6, 3.3   # ASSUMED
# screws: M2 x 14 self-drilling, countersunk, from below
SCREW_CLEAR_D, SCREW_HEAD_D = 2.4, 4.2
PILOT_D, PILOT_DEPTH = 1.8, 7.0
SCREW_L = 14.0   # M2 x 14, measured from the head top (flush with the underside)
PILLAR_OD = 5.6
PILLAR_GAP = 0.1                    # pillar bottom above the PCB top

# ---- derived
Z_PCB_BOT = FLOOR + STANDOFF
Z_PCB_TOP = Z_PCB_BOT + PCB_T
Z_WALL = Z_PCB_TOP + H_INT           # top of the base walls = lid underside
IW, IH = PCB_W + 2 * CLR, PCB_H + 2 * CLR
OW, OH = IW + 2 * WALL, IH + 2 * WALL
CX, CY = PCB_W / 2, PCB_H / 2
MIN3 = (Align.CENTER, Align.CENTER, Align.MIN)


def pcb(x, y, z=0.0):
    return (x, PCB_H - y, z)


def block(w, d, h, x, y, z):
    """Axis-aligned box with min-z at z, centred on x, y."""
    return Pos(x, y, z) * Box(w, d, h, align=MIN3)


def cyl(d, h, x, y, z):
    return Pos(x, y, z) * Cylinder(d / 2, h, align=MIN3)


def tube(od, idm, h, x, y, z):
    return cyl(od, h, x, y, z) - cyl(idm, h, x, y, z)


def rrect(w, d, r, h, z):
    return Pos(CX, CY, z) * extrude(RectangleRounded(w, d, r), amount=h)


# ================= base =================
base = rrect(OW, OH, CORNER_R, Z_WALL, 0)
base -= rrect(IW, IH, 0.6, Z_WALL, FLOOR)
cs = (SCREW_HEAD_D - SCREW_CLEAR_D) / 2            # 90 degree countersink depth
for (hx, hy) in HOLES:
    x, y, _ = pcb(hx, hy)
    base += cyl(6.4, STANDOFF + 0.01, x, y, FLOOR - 0.01)                  # standoff
    base -= cyl(SCREW_CLEAR_D, Z_PCB_BOT + 1, x, y, -1)                      # screw clearance, floor to standoff top
    base -= Pos(x, y, 0) * Cone(SCREW_HEAD_D / 2, SCREW_CLEAR_D / 2, cs, align=MIN3)   # countersink in the underside
# USB-C opening through the north wall
usb_zc = Z_PCB_TOP + SOCKET_H + NANO_T + USB_H / 2
usb_z0 = usb_zc - USB_SLOT_H / 2
# stadium (full-round ends) USB-C opening; its top arc is split between the wall and the lid, seam at the wall top
slot_len = WALL + 2.0
slot_end_y = PCB_H + CLR + WALL + 1.0
slot = Pos(USB_X, slot_end_y, usb_zc) * (Rot(90, 0, 0) * extrude(SlotOverall(USB_SLOT_W, USB_SLOT_H), amount=slot_len))
base -= slot
nano_zb = Z_PCB_TOP + SOCKET_H
pocket_depth = NANO_OVERHANG - CLR + 0.5          # the nano board is wider than the plug slot
base -= block(NANO_W + 1.2, pocket_depth + 0.3, Z_WALL - usb_z0 + 1, USB_X, PCB_H + CLR + pocket_depth / 2 - 0.15, usb_z0)   # same floor as the opening: no sliver step

# ================= lid =================
lid = rrect(OW, OH, CORNER_R, LID_T, Z_WALL)
tw, th = IW - 2 * TONGUE_CLR, IH - 2 * TONGUE_CLR
tongue = rrect(tw, th, 1.0, TONGUE_H, Z_WALL - TONGUE_H) - rrect(tw - 2 * TONGUE_T, th - 2 * TONGUE_T, 0.6, TONGUE_H, Z_WALL - TONGUE_H)
tongue -= slot
tongue -= block(NANO_W + 1.2, WALL + 6, TONGUE_H + 1, USB_X, PCB_H + CLR + 1, Z_WALL - TONGUE_H - 0.5)
lid = lid + tongue
lid -= slot
# screw pillars: hang from the lid down to just above the PCB, pilot hole from below
mx0, my0, mx1, my1 = OLED_MODULE
mxc, myc, _ = pcb((mx0 + mx1) / 2, (my0 + my1) / 2)
module_keepout = block(mx1 - mx0 + 1.0, my1 - my0 + 1.0, 30, mxc, myc, 0)     # module outline + 0.5 mm (top-left pillar is notched)
pz0 = Z_PCB_TOP + PILLAR_GAP
for (hx, hy) in HOLES:
    x, y, _ = pcb(hx, hy)
    pillar = cyl(PILLAR_OD, Z_WALL - pz0 + 0.01, x, y, pz0) - module_keepout
    pillar -= cyl(PILOT_D, PILOT_DEPTH, x, y, pz0 - 0.01)
    lid += pillar
# encoder boss: presses on the encoder body so push force does not load the solder joints
ex, ey, _ = pcb(*ENC_XY)
boss_h = H_INT - ENC_BODY_H
lid += tube(ENC_BOSS_D, ENC_HOLE_D, boss_h + 0.01, ex, ey, Z_WALL - boss_h)
# finger dish: solid pad under the dish, then a 45 degree conical cut from the top face
dish_floor_z = Z_WALL + LID_T - DISH_DEPTH
lid += cyl(DISH_SKIRT_D, Z_WALL + 0.5 - (dish_floor_z - DISH_FLOOR_T), ex, ey, dish_floor_z - DISH_FLOOR_T)
lid -= Pos(ex, ey, dish_floor_z) * Cone(DISH_FLOOR_D / 2, DISH_FLOOR_D / 2 + DISH_DEPTH + 0.01, DISH_DEPTH + 0.01, align=(Align.CENTER, Align.CENTER, Align.MIN))
lid -= cyl(ENC_HOLE_D, LID_T + DISH_FLOOR_T + 4, ex, ey, dish_floor_z - DISH_FLOOR_T - 1)
# OLED window with a 45 degree bevel on the visible side
x0, y0, x1, y1 = OLED_WIN
wcx, wcy, _ = pcb((x0 + x1) / 2, (y0 + y1) / 2)
win_w, win_h = x1 - x0 + 2 * OLED_WIN_PAD, y1 - y0 + 2 * OLED_WIN_PAD
lid -= block(win_w, win_h, LID_T + 2, wcx, wcy, Z_WALL - 1)
lid -= Pos(wcx, wcy, Z_WALL + LID_T - WIN_CHAMFER) * extrude(Rectangle(win_w, win_h), amount=WIN_CHAMFER + 0.01, taper=-45)
# reset pin hole with a guide tube
rx, ry, _ = pcb(*RESET_XY)
tube_h = H_INT - RESET_BTN_H - 0.8
lid += tube(RESET_TUBE_D, RESET_HOLE_D, tube_h + 0.01, rx, ry, Z_WALL - tube_h)
lid -= cyl(RESET_HOLE_D, LID_T + 2, rx, ry, Z_WALL - 1)

# ================= fit-check ghosts (not exported) =================
ghost = {}
ghost["pcb"] = block(PCB_W, PCB_H, PCB_T, CX, CY, Z_PCB_BOT)
nx, ny, _ = pcb(USB_X, 15.2)
nano_z = Z_PCB_TOP
for i, sx in enumerate((-7.62, 7.62)):
    ghost["socket_%d" % i] = block(2.8, 30.6, SOCKET_H, nx + sx, pcb(0, 15.0)[1], nano_z)
ghost["nano"] = block(NANO_W, 33.4, NANO_T, nx, ny, nano_z + SOCKET_H)
ux, uy, _ = pcb(USB_X, -1.5 + 3.65)
ghost["usb_c"] = block(9.0, 7.3, USB_H, ux, uy, nano_z + SOCKET_H + NANO_T)
ox, oy, _ = pcb(19.0, 19.4)
ghost["oled"] = block(27.3, 28.8, 4.0, ox, oy, Z_PCB_TOP + 2.5)      # ASSUMED: module underside +2.5, 4 mm thick
ghost["encoder_body"] = block(12.0, 12.0, ENC_BODY_H, ex, ey, Z_PCB_TOP)
ghost["encoder_bushing"] = Pos(ex, ey, Z_PCB_TOP + ENC_BODY_H) * Cylinder(3.5, 7.0, align=MIN3)
ghost["reset_btn"] = block(6.0, 6.0, RESET_BTN_H, rx, ry, Z_PCB_TOP)
for i, (hx, hy) in enumerate(HOLES):                                  # M2 screw shanks
    gx, gy, _ = pcb(hx, hy)
    ghost["screw_%d" % i] = cyl(2.0, SCREW_L - cs, gx, gy, cs)
