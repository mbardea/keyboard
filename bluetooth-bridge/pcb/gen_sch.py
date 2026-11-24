"""Generate bridge.kicad_sch + bridge.kicad_sym from the netlist in gen_board.py.

Run: python3 gen_sch.py   (in pcb/). Every connected pin gets a local label with the net name,
so the schematic and the board share one netlist. Unused nice!nano pins get no-connect flags.
"""
import os
import uuid
from gen_board import PARTS, NETS

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = "bridge"
ROOT = str(uuid.uuid5(uuid.NAMESPACE_URL, "ble-bridge-root"))


def uid(*key):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "ble-bridge/" + "/".join(map(str, key))))


FONT = "(effects (font (size 1.27 1.27)))"
FONT_H = "(effects (font (size 1.27 1.27)) hide)"
G = 1.27


class Sym:
    """Rectangle symbol. left/right/top: lists of (name, number, y_mm or x_mm)."""

    def __init__(self, name, prefix, left, right, top=(), half_w=7.62, footprint="", datasheet=""):
        self.name, self.prefix, self.footprint = name, prefix, footprint
        self.left, self.right, self.top = left, right, top
        self.half_w = half_w
        ys = [p[2] for p in left + right]
        self.ymax = (max(ys) if ys else 0) + 2.54
        self.ymin = (min(ys) if ys else 0) - 2.54
        if top:
            self.ymax += 2.54
        self.pins = {}  # number -> (name, x, y, angle) in symbol coords (y up)
        out = half_w + 2.54
        for n, num, y in left:
            self.pins[num] = (n, -out, y, 0)
        for n, num, y in right:
            self.pins[num] = (n, out, y, 180)
        for n, num, x in top:
            self.pins[num] = (n, x, self.ymax + 2.54, 270)

    def lib_text(self, indent=""):
        s = []
        a = s.append
        a(f'(symbol "{self.name}" (pin_names (offset 1.016)) (exclude_from_sim no) (in_bom yes) (on_board yes)')
        a(f'  (property "Reference" "{self.prefix}" (at 0 {self.ymax + 6.35:.2f} 0) {FONT})')
        a(f'  (property "Value" "{self.name}" (at 0 {self.ymin - 2.54:.2f} 0) {FONT})')
        a(f'  (property "Footprint" "{self.footprint}" (at 0 0 0) {FONT_H})')
        a(f'  (property "Datasheet" "" (at 0 0 0) {FONT_H})')
        a(f'  (symbol "{self.name}_0_1"')
        a(f'    (rectangle (start {-self.half_w} {self.ymax}) (end {self.half_w} {self.ymin})'
          f' (stroke (width 0.254) (type default)) (fill (type background))))')
        a(f'  (symbol "{self.name}_1_1"')
        for num, (n, x, y, ang) in self.pins.items():
            a(f'    (pin passive line (at {x:.2f} {y:.2f} {ang}) (length 2.54)'
              f' (name "{n}" {FONT}) (number "{num}" {FONT}))')
        a('  )')
        a(')')
        return "\n".join(s)


def rows(items, start=None):
    """items: list of (name, num) -> with y descending from the centre."""
    n = len(items)
    y0 = (n - 1) * G if start is None else start
    return [(nm, num, y0 - 2 * G * i) for i, (nm, num) in enumerate(items)]


NN_L = [("TX0/P0.06", "1"), ("RX1/P0.08", "2"), ("GND", "3"), ("GND", "4"), ("P0.17 SDA", "5"),
        ("P0.20 SCL", "6"), ("P0.22 SW", "7"), ("P0.24 A", "8"), ("P1.00 B", "9"), ("P0.11", "10"),
        ("P1.04", "11"), ("P1.06", "12")]
NN_R = [("BATIN/P0.04", "24"), ("GND", "23"), ("RST", "22"), ("VCC", "21"), ("AIN7/P0.31", "20"),
        ("AIN5/P0.29", "19"), ("AIN0/P0.02", "18"), ("P1.15", "17"), ("P1.13", "16"),
        ("P1.11", "15"), ("NFC2/P0.10", "14"), ("NFC1/P0.09", "13")]
# left column top->bottom is pad 1..12, right column top->bottom is pad 24..13
SYMS = {
    "nice_nano": Sym("nice_nano", "U", rows(NN_L), rows(NN_R),
                     top=[("P1.01", "31", -10.16), ("P1.02", "32", 0.0), ("P1.07", "33", 10.16)],
                     half_w=22.86, footprint="bridge:nice_nano"),
    "OLED_4Pin": Sym("OLED_4Pin", "J", rows([("GND", "1"), ("VCC", "2"), ("SCL", "3"), ("SDA", "4")]), [],
                     half_w=5.08, footprint="bridge:OLED_4Pin"),
    "RotaryEncoder_EC11": Sym("RotaryEncoder_EC11", "SW", rows([("A", "A"), ("C", "C"), ("B", "B"), ("MP", "MP")]),
                              rows([("S1", "S1"), ("S2", "S2")], start=G), half_w=6.35,
                              footprint="bridge:RotaryEncoder_EC11"),
    "SW_Reset_2pin": Sym("SW_Reset_2pin", "SW", rows([("1", "1")], start=0), rows([("2", "2")], start=0), half_w=5.08,
                       footprint="Button_Switch_THT:SW_CW_GPTS203211B"),
    "PinHeader_1x04": Sym("PinHeader_1x04", "J", rows([("3V3", "1"), ("SWDIO", "2"), ("SWCLK", "3"), ("GND", "4")]), [],
                          half_w=5.08, footprint="Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical"),
    "MountingHole": Sym("MountingHole_3.2mm_M3", "H", [], [], half_w=3.81, footprint="MountingHole:MountingHole_3.2mm_M3"),
    "R": Sym("R", "R", rows([("1", "1")], start=0), rows([("2", "2")], start=0), half_w=3.81,
             footprint="Resistor_SMD:R_1206_3216Metric"),
}
# footprint key in PARTS -> symbol
KIND = {"nice_nano": "nice_nano", "OLED_4Pin": "OLED_4Pin", "RotaryEncoder_EC11": "RotaryEncoder_EC11",
        "SW_CW_GPTS203211B": "SW_Reset_2pin", "PinHeader_1x04_P2.54mm_Vertical": "PinHeader_1x04",
        "R_1206_3216Metric": "R"}
# sheet positions (mm, on 1.27 grid) of symbol origins
POS = {"U1": (228.6, 101.6), "J1": (88.9, 63.5), "SW1": (88.9, 114.3),
       "SW2": (88.9, 152.4), "J2": (88.9, 177.8), "R1": (139.7, 63.5), "R2": (139.7, 88.9)}
FLYING = {"SWDIO", "SWCLK"}  # flying wires to nice!nano underside pads, not on the board
FIX = {}


def snap(v):
    return round(round(v / G) * G, 2)


def build():
    lib_syms = "\n".join(f"(symbol \"{LIB}:{s.name}\"" + s.lib_text()[len(f'(symbol "{s.name}"'):]
                         for s in SYMS.values())
    out = []
    a = out.append
    a(f'(kicad_sch (version 20250114) (generator "gen_sch.py") (generator_version "9.0")')
    a(f'  (uuid "{ROOT}") (paper "A3")')
    a('  (title_block (title "BLE keyboard bridge carrier") (rev "0.1")')
    a('    (comment 1 "nice!nano + SSD1306 OLED + EC11 encoder + reset + SWD header")')
    a('    (comment 2 "Generated by gen_sch.py from gen_board.py. Edit there, not here."))')
    a("  (lib_symbols")
    a(lib_syms)
    a("  )")
    nets_used = set()
    for ref, (lib, fpname, x, y, rot, padnets, value) in PARTS.items():
        s = SYMS[KIND[fpname]]
        ox, oy = POS[ref]
        val = FIX.get(ref, value)
        a(f'  (symbol (lib_id "{LIB}:{s.name}") (at {ox} {oy} 0) (unit 1) (exclude_from_sim no) (in_bom yes)'
          f' (on_board yes) (dnp {"yes" if ref in ("R1", "R2") else "no"}) (uuid "{uid("sym", ref)}")')
        a(f'    (property "Reference" "{ref}" (at {ox} {oy - s.ymax - 6.35:.2f} 0) {FONT})')
        a(f'    (property "Value" "{val}" (at {ox} {oy - s.ymin + 2.54:.2f} 0) {FONT})')
        a(f'    (property "Footprint" "{s.footprint}" (at {ox} {oy} 0) {FONT_H})')
        a(f'    (property "Datasheet" "" (at {ox} {oy} 0) {FONT_H})')
        for num in s.pins:
            a(f'    (pin "{num}" (uuid "{uid("pin", ref, num)}"))')
        a(f'    (instances (project "bridge" (path "/{ROOT}" (reference "{ref}") (unit 1))))')
        a('  )')
        for num, (pn, px, py, ang) in s.pins.items():
            sx, sy = round(ox + px, 2), round(oy - py, 2)
            net = padnets.get(num)
            if net in FLYING:
                a(f'  (no_connect (at {sx} {sy}) (uuid "{uid("nc", ref, num)}"))')
            elif net:
                nets_used.add(net)
                if ang == 0:      # pin on the left, label extends left
                    lang, just = 180, "right"
                elif ang == 180:
                    lang, just = 0, "left"
                else:
                    lang, just = 90, "left"
                a(f'  (global_label "{net}" (shape bidirectional) (at {sx} {sy} {lang}) (effects (font (size 1.27 1.27)) (justify {just}))'
                  f' (uuid "{uid("lbl", ref, num)}"))')
            elif ref == "U1":
                a(f'  (no_connect (at {sx} {sy}) (uuid "{uid("nc", ref, num)}"))')
    hs = SYMS["MountingHole"]
    for i in range(1, 5):
        ox, oy = 150.0 + 20.32 * (i - 1), 177.8
        a(f'  (symbol (lib_id "{LIB}:{hs.name}") (at {ox} {oy} 0) (unit 1) (exclude_from_sim no) (in_bom no)'
          f' (on_board yes) (dnp no) (uuid "{uid("sym", "H%d" % i)}")')
        a(f'    (property "Reference" "H{i}" (at {ox} {oy - hs.ymax - 6.35:.2f} 0) {FONT})')
        a(f'    (property "Value" "{hs.name}" (at {ox} {oy - hs.ymin + 2.54:.2f} 0) {FONT})')
        a(f'    (property "Footprint" "{hs.footprint}" (at {ox} {oy} 0) {FONT_H})')
        a(f'    (property "Datasheet" "" (at {ox} {oy} 0) {FONT_H})')
        a(f'    (instances (project "bridge" (path "/{ROOT}" (reference "H{i}") (unit 1))))')
        a('  )')
    a(f'  (text "J2 SWDIO/SWCLK: flying wires to the SWD pads on the nice!nano underside (not on this board)."'
      f' (at 76.2 190.5 0) (effects (font (size 1.27 1.27)) (justify left)) (uuid "{uid("note")}"))')
    a('  (sheet_instances (path "/" (page "1")))')
    a(")")
    open(HERE + "/bridge.kicad_sch", "w").write("\n".join(out) + "\n")
    open(HERE + "/bridge.kicad_sym", "w").write(
        '(kicad_symbol_lib (version 20241209) (generator "gen_sch.py") (generator_version "9.0")\n'
        + "\n".join(s.lib_text() for s in SYMS.values()) + "\n)\n")
    open(HERE + "/sym-lib-table", "w").write(
        '(sym_lib_table\n  (version 7)\n  (lib (name "bridge")(type "KiCad")'
        '(uri "${KIPRJMOD}/bridge.kicad_sym")(options "")(descr "Bridge carrier symbols"))\n)\n')
    unused = set(NETS) - nets_used
    print("wrote bridge.kicad_sch, bridge.kicad_sym; unused nets:", unused or "none")


if __name__ == "__main__":
    build()
