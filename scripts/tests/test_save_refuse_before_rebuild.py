"""rel014 forward-port: a refused save must leave the running campaign alone. The compat-chassis catalog rebuild
(reloadForModLayers resets the roster) may only run after the VariantCount bound has refused or accepted the file."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def test_bad_variant_count_refuses_before_catalog_rebuild():
    src = (ROOT / "code/logisticsdata_save.cpp").read_text(encoding="utf-8", errors="replace")
    scan = src.split("savedChassisWanted = mc2::inventory_restore::savedChassisStems(named);", 1)[0]
    tail = scan.rsplit("file.readIdLong(\"VariantCount\", count);", 1)[1]
    assert "variantCountValid(count)" in tail
    assert "return std::unexpected(INVALID_FILE_NAME);" in tail
    assert "reloadForModLayers()" not in scan.rsplit("validateCampaignSave(file)", 1)[1].split("VariantCount", 1)[0]
