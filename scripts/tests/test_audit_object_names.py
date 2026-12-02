"""Pins the "UNDEFINED" building/gate/turret label audit (scripts/audit_object_names.py).

A stock LegacyTextAlias beats a mod's direct String legacyId, and stock aliases point the 33xxx/34xxx name slots at
placeholder rows ("undefined"). The mod's real text must win (MC2Strings.cpp StoreStringRecord)."""
import os
import pytest

from scripts import audit_object_names as audit

STOCK = '''String {
    key = "legacy.mc2res.33050"
    text = "undefined"
    legacyId = 33050
    source = "mc2res"
}

String {
    key = "mechlopedia.component.050_undefined.abbreviation"
    text = "undefined"
    legacyId = 33050
    source = "mechlopedia"
}

LegacyTextAlias {
    legacyId = 33050
    textKey = "mechlopedia.component.050_undefined.abbreviation"
}

String {
    key = "legacy.mc2res.30163"
    text = "Building"
    legacyId = 30163
    source = "mc2res"
}
'''
MOD = '''String {
    key = "cveg.dll.33050"
    text = "S Medium Gate 4"
    legacyId = 33050
    source = "cveg_dll"
}

String {
    key = "cveg.dll.34073"
    text = "undefined"
    legacyId = 34073
    source = "cveg_dll"
}
'''


@pytest.fixture
def layers(tmp_path):
    for root, body in (("stock", STOCK), ("mod", MOD)):
        d = tmp_path / root / "data" / "defs" / "text" / "en_us"
        d.mkdir(parents=True)
        (d / "a.fit").write_text(body, encoding="utf-8")
    return str(tmp_path / "stock"), [str(tmp_path / "mod")]


def test_stock_alias_hides_mod_text_until_fixed(layers):
    stock, mods = layers
    assert audit.resolves(audit.build_catalog(stock, mods, False), 3050)[1] is True
    text, undefined = audit.resolves(audit.build_catalog(stock, mods, True), 3050)
    assert (text, undefined) == ("S Medium Gate 4", False)


def test_unnamed_slot_stays_undefined_for_the_type_fallback(layers):
    stock, mods = layers
    assert audit.resolves(audit.build_catalog(stock, mods, True), 34073 - 30000)[1] is True


def test_missing_field_defaults_to_the_stock_building_slot(layers):
    stock, mods = layers
    assert audit.resolves(audit.build_catalog(stock, mods, True), None) == ("Building", False)


@pytest.mark.skipif(not os.path.isdir(os.path.join(audit.DEFAULT_INSTALL, "mods", "mother-s-clan-f4fe2232")),
                    reason="owner install with the Mother's Clan mod not present")
def test_mothers_clan_diabolopyramid_has_no_undefined_after_the_string_fix():
    rows = audit.audit_install(audit.DEFAULT_INSTALL, only="mother-s-clan-f4fe2232")["mother-s-clan-f4fe2232"]
    assert rows["diabolopyramid"]["before"] > 100
    # a few types share a slot with another mod's paragraph: objectNameSlot's type fallback names those
    assert rows["diabolopyramid"]["after_strings"] <= 6
