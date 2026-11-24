"""Generate the bridge carrier board (placement + nets). Run: python3 gen_board.py

Single source of truth for the netlist; route_board.py routes and checks it.
Units: mm, origin top-left of the board, y down.
"""
import os
import pcbnew
from pcbnew import FromMM as mm, VECTOR2I

HERE = os.path.dirname(os.path.abspath(__file__))
STD = "/usr/share/kicad/footprints/"
W, H = 76.0, 41.0

NETS = ["GND", "+3V3", "SDA", "SCL", "ENC_SW", "ENC_A", "ENC_B", "RESET"]
FLYING = {"SWDIO", "SWCLK"}  # J2 pins wired by flying wire: no-connect on the board

# ref: (library dir, footprint, x, y, rotation, {pad: net}, value)
PARTS = {
    "U1": (HERE + "/bridge.pretty", "nice_nano", 43.0, 16.5, 270,
           {"3": "GND", "4": "GND", "5": "SDA", "6": "SCL", "7": "ENC_SW", "8": "ENC_A",
            "9": "ENC_B", "21": "+3V3", "22": "RESET", "23": "GND"}, "nice!nano"),
    # OLED module (GND, VCC, SCL, SDA), left of the nice!nano; header on the module TOP edge (text upright), module extends south
    "J1": (HERE + "/bridge.pretty", "OLED_4Pin", 15.19, 6.5, 0,
           {"1": "GND", "2": "+3V3", "3": "SCL", "4": "SDA"}, "OLED SSD1306 I2C"),
    "SW1": (HERE + "/bridge.pretty", "RotaryEncoder_EC11", 64.0, 22.0, 0,
            {"A": "ENC_A", "B": "ENC_B", "C": "GND", "S1": "ENC_SW", "S2": "GND", "MP": "GND"},
            "EC11 encoder"),
    "SW2": (STD + "Button_Switch_THT.pretty", "SW_CW_GPTS203211B", 61.5, 4.65, 0,
            {"1": "RESET", "2": "GND"}, "RESET"),
    "J2": (STD + "Connector_PinHeader_2.54mm.pretty", "PinHeader_1x04_P2.54mm_Vertical", 55.0, 35.5, 90,
           {"1": "+3V3", "2": "SWDIO", "3": "SWCLK", "4": "GND"}, "SWD"),
    "R1": (STD + "Resistor_SMD.pretty", "R_1206_3216Metric", 9.5, 2.5, 0,
           {"1": "+3V3", "2": "SDA"}, "4.7k"),
    "R2": (STD + "Resistor_SMD.pretty", "R_1206_3216Metric", 15.0, 2.5, 0,
           {"1": "+3V3", "2": "SCL"}, "4.7k"),
}
REF_POS = {"R1": (9.5, 0.8), "R2": (15.0, 0.8), "SW2": (64.0, 12.5)}  # silk reference positions
HOLES = [(3.5, 3.5), (W - 3.5, 3.5), (3.5, H - 3.5), (W - 3.5, H - 3.5)]
LABELS = [  # text, x, y, size
    ("BLE KBD BRIDGE v0.1", 20, 39.0, 1.0),
    ("GND VCC SCL SDA", 19.0, 4.2, 0.8),
    ("3V3 DIO CLK GND", 58.8, 33.1, 0.8),
    ("RESET", 58.9, 7.3, 0.8, 90),
]
# nice!nano antenna end (south): no copper under it
KEEPOUT = (33.0, 24.5, 53.0, H)


# Assumed OLED module body (flat above the carrier, header on its top edge, text upright). x0, y0, x1, y1, mm.
OLED_MODULE = (5.35, 5.0, 32.65, 33.8)
OLED_WINDOW = (8.0, 12.5, 30.0, 23.5)  # glass area, assumed 22 x 11


def add_module_outline(board):
    """OLED module outline, glass window and size on the top silkscreen."""
    for (x0, y0, x1, y1) in (OLED_MODULE, OLED_WINDOW):
        r = pcbnew.PCB_SHAPE(board)
        r.SetShape(pcbnew.SHAPE_T_RECT)
        r.SetStart(VECTOR2I(mm(x0), mm(y0)))
        r.SetEnd(VECTOR2I(mm(x1), mm(y1)))
        r.SetLayer(pcbnew.F_SilkS)
        r.SetWidth(mm(0.15))
        board.Add(r)
    t = pcbnew.PCB_TEXT(board)
    t.SetText("OLED %.1f x %.1f" % (OLED_MODULE[2] - OLED_MODULE[0], OLED_MODULE[3] - OLED_MODULE[1]))
    t.SetPosition(VECTOR2I(mm((OLED_MODULE[0] + OLED_MODULE[2]) / 2), mm(18.0)))
    t.SetLayer(pcbnew.F_SilkS)
    t.SetTextSize(VECTOR2I(mm(1.0), mm(1.0)))
    t.SetTextThickness(mm(0.15))
    board.Add(t)


def add_keepout(board):
    """Copper-free rule area under the nice!nano antenna. Added after routing: freerouting chokes on it."""
    ko = pcbnew.ZONE(board)
    ko.SetIsRuleArea(True)
    ko.SetLayerSet(pcbnew.LSET.AllCuMask())
    ko.SetDoNotAllowCopperPour(True)
    ko.SetDoNotAllowTracks(True)
    ko.SetDoNotAllowVias(True)
    ko.SetDoNotAllowPads(False)
    ko.SetDoNotAllowFootprints(False)
    ko.SetZoneName("antenna_keepout")
    ol = ko.Outline()
    ol.NewOutline()
    for x, y in ((KEEPOUT[0], KEEPOUT[1]), (KEEPOUT[2], KEEPOUT[1]), (KEEPOUT[2], KEEPOUT[3]), (KEEPOUT[0], KEEPOUT[3])):
        ol.Append(mm(x), mm(y))
    board.Add(ko)


def nc_name(ref, num):
    """Net name KiCad gives a no-connect pin, so board and schematic agree."""
    import gen_sch
    pin = gen_sch.SYMS[gen_sch.KIND[PARTS[ref][1]]].pins[num][0]
    return "unconnected-(%s-%s-Pad%s)" % (ref, pin.replace("/", "{slash}"), num)


def build():
    board = pcbnew.CreateEmptyBoard()
    nets = {}
    for n in NETS:
        ni = pcbnew.NETINFO_ITEM(board, n)
        board.Add(ni)
        nets[n] = ni

    for ref, (lib, name, x, y, rot, padnets, value) in PARTS.items():
        fp = pcbnew.FootprintLoad(lib, name)
        fp.SetReference(ref)
        fp.SetValue(value)
        fp.SetPosition(VECTOR2I(mm(x), mm(y)))
        fp.SetOrientationDegrees(rot)
        fp.SetFPID(pcbnew.LIB_ID(os.path.basename(lib)[:-len(".pretty")], name))
        for pad in fp.Pads():
            net = padnets.get(pad.GetNumber())
            if net in FLYING or (net is None and ref == "U1"):
                net = nc_name(ref, pad.GetNumber())  # KiCad's own name for a no-connect pad
                if net not in nets:
                    ni = pcbnew.NETINFO_ITEM(board, net)
                    board.Add(ni)
                    nets[net] = ni
            if net:
                pad.SetNet(nets[net])
        if ref in ("R1", "R2"):
            fp.SetDNP(True)
        for item in list(fp.GraphicalItems()):  # move back silk to B.Fab: nothing printed on the back
            if item.GetLayer() == pcbnew.B_SilkS:
                item.SetLayer(pcbnew.B_Fab)
        fp.Value().SetVisible(False)
        if ref == "SW2":  # KiCad's body outline is offset from the pads: keep pads, don't print the body
            for item in list(fp.GraphicalItems()):
                if item.GetLayer() in (pcbnew.F_SilkS, pcbnew.F_CrtYd):
                    item.SetLayer(pcbnew.F_Fab)
        fp.Reference().SetTextSize(VECTOR2I(mm(0.8), mm(0.8)))
        fp.Reference().SetTextThickness(mm(0.12))
        if ref in REF_POS:
            fp.Reference().SetPosition(VECTOR2I(mm(REF_POS[ref][0]), mm(REF_POS[ref][1])))
            fp.Reference().SetTextAngleDegrees(0)
        board.Add(fp)

    for i, (x, y) in enumerate(HOLES, 1):
        fp = pcbnew.FootprintLoad(STD + "MountingHole.pretty", "MountingHole_3.2mm_M3")
        fp.SetFPID(pcbnew.LIB_ID("MountingHole", "MountingHole_3.2mm_M3"))
        fp.SetReference("H%d" % i)
        fp.Reference().SetVisible(False)
        fp.Value().SetVisible(False)
        fp.SetPosition(VECTOR2I(mm(x), mm(y)))
        board.Add(fp)

    edge = pcbnew.PCB_SHAPE(board)
    edge.SetShape(pcbnew.SHAPE_T_RECT)
    edge.SetStart(VECTOR2I(0, 0))
    edge.SetEnd(VECTOR2I(mm(W), mm(H)))
    edge.SetLayer(pcbnew.Edge_Cuts)
    edge.SetWidth(mm(0.1))
    board.Add(edge)

    for text, x, y, size, *rot in LABELS:
        t = pcbnew.PCB_TEXT(board)
        t.SetText(text)
        t.SetPosition(VECTOR2I(mm(x), mm(y)))
        t.SetLayer(pcbnew.F_SilkS)
        if rot:
            t.SetTextAngleDegrees(rot[0])
        t.SetTextSize(VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(size / 6))
        board.Add(t)

    add_module_outline(board)

    ds = board.GetDesignSettings()
    nc = ds.m_NetSettings.GetDefaultNetclass()
    nc.SetTrackWidth(mm(0.3))
    nc.SetClearance(mm(0.2))
    nc.SetViaDiameter(mm(0.6))
    nc.SetViaDrill(mm(0.3))
    return board


if __name__ == "__main__":
    b = build()
    os.makedirs(HERE + "/build", exist_ok=True)
    out = HERE + "/build/bridge_unrouted.kicad_pcb"
    b.Save(out)
    print("wrote", out)
