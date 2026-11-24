"""Send the case to the OCP CAD Viewer in VS Code (open it first: command palette, "OCP CAD Viewer: Open viewer").
Run: ~/venvs/cad/bin/python preview.py
"""
from ocp_vscode import show, set_port
from case import base, lid, ghost

set_port(3939)
show(base, lid, *ghost.values(),
     names=["base", "lid"] + list(ghost),
     colors=["#d9d9d9", "#d9d9d9"] + ["#4caf50"] * len(ghost),
     alphas=[1.0, 1.0] + [0.9] * len(ghost),
     reset_camera=None)
