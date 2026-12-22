"""734 (Astra HIGH #83, #84): a cancelled or refused location drag restores the component to its ORIGINAL body location,
and a reference-only (canon) selection puts the dropdown back on the previously selected variant, not on the lab's draft name.
The screen cannot be linked into a doctest, so these pin the source shape."""
import re
from pathlib import Path

LAB = (Path(__file__).resolve().parents[2] / "code/mechlabscreen.cpp").read_text(encoding="utf-8", errors="replace")


def body(signature):
    start = LAB.index(signature)
    return LAB[start:LAB.index("\n}\n", start)]


def test_drag_start_records_the_origin_body_location():
    update = body("void MechLabScreen::updateLocationInput()")
    assert re.search(r"dragBodyLocation\s*=\s*dragPanel", update)
    assert update.index("dragBodyLocation = dragPanel") < update.index("removeComponent( it.x, it.y )")


def test_cancel_and_refused_drop_restore_into_the_origin_location():
    for sig in ("void MechLabScreen::endDragLocation()", "void MechLabScreen::updateLocationInput()"):
        restore = [m for m in re.findall(r"addComponent\( pDragComponent, selI, selJ[^)]*\)", body(sig))]
        assert restore, sig
        assert all("dragBodyLocation" in m for m in restore), (sig, restore)


def test_reference_only_selection_restores_the_previous_selection():
    swap = body("void MechLabScreen::swapVariant()")
    assert re.search(r"(const )?std::string previousName\s*=\s*varName\s*;", swap)
    assert swap.index("previousName") < swap.index("varName = variantList.EditBox().entry()")
    ref = swap[swap.index("(reference only)"):]
    assert "setEntry( previousName )" in ref and "varName = previousName" in ref
    assert "setEntry( pVariant->getName() )" not in ref
