"""Route build/bridge_unrouted.kicad_pcb with freerouting, pour GND, save bridge.kicad_pcb.
Run: python3 route_board.py   (needs java and ../../freerouting-1.9.0.jar)
"""
import os
import subprocess
import pcbnew
from pcbnew import FromMM as mm, VECTOR2I

HERE = os.path.dirname(os.path.abspath(__file__))
JAR = os.path.abspath(HERE + "/../../freerouting-1.9.0.jar")
from gen_board import W, H, add_keepout

board = pcbnew.LoadBoard(HERE + "/build/bridge_unrouted.kicad_pcb")
dsn, ses = HERE + "/build/_route.dsn", HERE + "/build/_route.ses"
pcbnew.ExportSpecctraDSN(board, dsn)
subprocess.run(["xvfb-run", "-a", "java", "-jar", JAR, "-de", dsn, "-do", ses, "-mp", "30"], check=True, cwd=HERE + "/build",
               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
if not pcbnew.ImportSpecctraSES(board, ses):
    raise SystemExit("SES import failed")

add_keepout(board)
gnd = board.FindNet("GND")
for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(gnd)
    z.SetLocalClearance(mm(0.25))
    z.SetMinThickness(mm(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in ((0.4, 0.4), (W - 0.4, 0.4), (W - 0.4, H - 0.4), (0.4, H - 0.4)):
        ol.Append(mm(x), mm(y))
    board.Add(z)
pcbnew.ZONE_FILLER(board).Fill(board.Zones())

board.Save(HERE + "/bridge.kicad_pcb")
tr = [t for t in board.GetTracks()]
print("tracks/vias:", len(tr), "saved bridge.kicad_pcb")
