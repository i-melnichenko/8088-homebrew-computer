"""Compare a release tag with the revision on the board silkscreen."""
import sys

import pcbnew


path, revision = sys.argv[1:]
board = pcbnew.LoadBoard(path)
revisions = {
    item.GetText()
    for item in board.GetDrawings()
    if isinstance(item, pcbnew.PCB_TEXT)
    and item.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS)
    and item.GetText().startswith("Rev. ")
}
if revisions != {f"Rev. {revision}"}:
    found = ", ".join(sorted(revisions)) or "none"
    sys.exit(f"::error file={path}::Expected only Rev. {revision} on the silkscreen, found {found}")
