"""Stand-in content gate and pool install (queue lane 161)."""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.mc1_convert import content, install_pool  # noqa: E402
from tools.mc1_convert.errors import ConvertError  # noqa: E402
from tools.pak_append import PacketRecord, make_zlib_payload, read_packets, write_pak  # noqa: E402


def mech_fit(name, app):
    return (f'FITini\r\n[ObjectClass]\r\nl ObjectTypeNum = 2\r\n[ObjectType]\r\nst Name = "{name}"\r\n'
            f'st AppearanceName = "{app}"\r\nFITend\r\n').encode()


def make_install(root: Path, fits: list[bytes], csvs=(), tgls=()):
    (root / "data" / "objects").mkdir(parents=True)
    (root / "data" / "tgl").mkdir(parents=True)
    write_pak([PacketRecord(i, 4, make_zlib_payload(f)) for i, f in enumerate(fits)], root / "data/objects/object2.pak")
    for c in csvs:
        (root / "data/objects" / f"{c}.csv").write_text("x", encoding="ascii")
    for t in tgls:
        (root / "data/tgl" / f"{t}.tgl").write_bytes(b"tgl")


def mission(*profiles):
    return SimpleNamespace(parts=[SimpleNamespace(profile=p) for p in profiles])


STAND = {"profiles": {
    "PM100100": {"object_number": 2, "profile": "PM207300", "csv": "commando", "variant": 2, "pool": "mco"},
    "PM200400": {"object_number": 1, "profile": "PM207300", "csv": "uller", "variant": 0, "pool": "stock"},
    "PV22701": {"object_number": 0, "profile": "pv20500", "csv": "Harasser"},
}, "profile_fallback": {"*": {"object_number": 0, "profile": "pv20500", "csv": "Harasser"}}}


class GateTest(unittest.TestCase):
    def test_stock_only_install_names_every_missing_file(self):
        with tempfile.TemporaryDirectory() as d:
            make_install(Path(d), [b"FITini\r\n[ObjectType]\r\nst Name = \"Harasser\"\r\nFITend\r\n",
                                   mech_fit("Uller", "uller")], csvs=["uller"], tgls=["uller"])
            with self.assertRaises(ConvertError) as cm:
                content.gate(mission("PM100100", "PM200400", "PV22701"), STAND, Path(d))
            msg = str(cm.exception)
            self.assertIn("commando.csv missing", msg)
            self.assertIn("object2.pak has 2 entries", msg)
            self.assertNotIn("PM200400", msg)   # the stock Uller is complete
            self.assertNotIn("Harasser.csv", msg)   # vehicles need no csv

    def test_none_install_skips(self):
        self.assertIs(content.gate(mission("PM100100"), STAND, None), STAND)

    def test_wrong_catalog_mech_id_is_caught(self):
        with tempfile.TemporaryDirectory() as d:
            make_install(Path(d), [b"", mech_fit("Uller", "uller"), mech_fit("Atlas", "atlas")],
                         csvs=["commando"], tgls=["atlas"])
            problems = content.check_content(content.used_profiles(mission("PM100100"), STAND), Path(d))
            self.assertTrue(any("'Atlas', not 'commando'" in p for p in problems), problems)


    def test_the_model_is_the_one_the_appearance_ini_names(self):
        """Stock JaegerMech: jaegermech.ini names "Jagermech". The gate asked for jaegermech.tgl and refused nine missions."""
        with tempfile.TemporaryDirectory() as d:
            make_install(Path(d), [b"", mech_fit("Uller", "uller")], csvs=["uller"], tgls=["ulerr"])
            used = content.used_profiles(mission("PM200400"), STAND)
            self.assertTrue(any("uller.tgl missing" in p for p in content.check_content(used, Path(d))))
            Path(d, "data/tgl/uller.ini").write_text('FITini\r\n[TGLData]\r\nst FileName0 = "Ulerr"\r\nFITend\r\n', encoding="ascii")
            self.assertEqual(content.check_content(used, Path(d)), [])


class PoolInstallTest(unittest.TestCase):
    def test_append_copy_map_then_gate_passes(self):
        with tempfile.TemporaryDirectory() as d:
            inst, pool = Path(d, "inst"), Path(d, "pool")
            make_install(inst, [b"FITini\r\nFITend\r\n", mech_fit("Uller", "uller")], csvs=["uller"], tgls=["uller"])
            make_install(pool, [b"FITini\r\nFITend\r\n", b"FITini\r\nFITend\r\n", mech_fit("Commando", "commando")],
                         csvs=["commando"], tgls=["commando", "commandox"])
            used = content.used_profiles(mission("PM100100", "PM200400"), STAND)
            jobs = install_pool.plan(used, {"mco": [pool]}, {})
            self.assertEqual([j["key"] for j in jobs], ["mco:2"])
            new_map = install_pool.apply(jobs, inst, {})
            self.assertEqual(new_map, {"mco:2": 2})
            self.assertEqual(len(read_packets(inst / "data/objects/object2.pak")), 3)
            self.assertTrue((inst / "data/tgl/commandox.tgl").is_file())
            self.assertTrue((inst / "data/objects/object2.pak.pre-mc1").is_file())
            self.assertEqual(json.loads((inst / content.POOL_MAP).read_text()), {"mco:2": 2})
            gated = content.gate(mission("PM100100", "PM200400"), STAND, inst)
            self.assertEqual(gated["profiles"]["PM100100"]["object_number"], 2)
            # idempotent: a second plan finds nothing to do
            self.assertEqual(install_pool.plan(used, {"mco": [pool]}, new_map), [])

    def test_refuses_to_shadow_a_different_stock_file(self):
        with tempfile.TemporaryDirectory() as d:
            inst, pool = Path(d, "inst"), Path(d, "pool")
            make_install(inst, [b"FITini\r\nFITend\r\n"], csvs=["commando"], tgls=[])
            (inst / "data/objects/commando.csv").write_text("stock", encoding="ascii")
            make_install(pool, [b"", b"", mech_fit("Commando", "commando")], csvs=["commando"], tgls=["commando"])
            jobs = install_pool.plan(content.used_profiles(mission("PM100100"), STAND), {"mco": [pool]}, {})
            with self.assertRaises(SystemExit) as cm:
                install_pool.apply(jobs, inst, {})
            self.assertIn("commando.csv differs", str(cm.exception))
            self.assertEqual(len(read_packets(inst / "data/objects/object2.pak")), 1)   # nothing written

    def test_chain_only_in_pool_tgl_fst_is_extracted_and_listed(self):
        # MC2X-REAP3 ships its tgl chains only inside tgl.fst (lane 440): plan finds them there, apply writes them loose,
        # a loose pool file wins over the same .fst member, and the manifest lists every staged file
        with tempfile.TemporaryDirectory() as d:
            inst, pool = Path(d, "inst"), Path(d, "pool")
            make_install(inst, [b"FITini\r\nFITend\r\n"])
            make_install(pool, [b"", b"", mech_fit("Commando", "commando")], csvs=["commando"], tgls=["commandox"])
            members = {"data\\tgl\\commando.tgl": b"fst-tgl", "data\\tgl\\commando.agl": b"fst-agl",
                       "data\\tgl\\128\\commando.tga": b"fst-tga", "data\\tgl\\commandox.tgl": b"fst-x",
                       "data\\tgl\\uller.tgl": b"other", "data\\objects\\commando.csv": b"not-tgl"}
            write_fst(pool / "tgl.fst", members)
            used = content.used_profiles(mission("PM100100"), STAND)
            jobs = install_pool.plan(used, {"mco": [pool]}, {})
            rels = sorted(f.rel.lower() for f in jobs[0]["files"])
            self.assertEqual(rels, ["data/objects/commando.csv", "data/tgl/128/commando.tga", "data/tgl/commando.agl",
                                    "data/tgl/commando.tgl", "data/tgl/commandox.tgl"])
            install_pool.apply(jobs, inst, {})
            self.assertEqual((inst / "data/tgl/commando.tgl").read_bytes(), b"fst-tgl")
            self.assertEqual((inst / "data/tgl/128/commando.tga").read_bytes(), b"fst-tga")
            self.assertEqual((inst / "data/tgl/commandox.tgl").read_bytes(), b"tgl")   # loose wins
            self.assertFalse((inst / "data/tgl/uller.tgl").exists())
            files = install_pool.write_manifest(inst, install_pool.plan(used, {"mco": [pool]}, {}))
            self.assertEqual([f.lower() for f in files], [
                "data/objects/commando.csv", "data/objects/mc1_pool_map.json", "data/objects/object2.pak",
                "data/tgl/128/commando.tga", "data/tgl/commando.agl", "data/tgl/commando.tgl", "data/tgl/commandox.tgl"])
            self.assertEqual(json.loads((inst / install_pool.POOL_FILES).read_text())["files"], files)

    def test_mech_without_a_tgl_anywhere_in_the_pool_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            pool = Path(d, "pool")
            make_install(pool, [b"", b"", mech_fit("Commando", "commando")], csvs=["commando"])
            with self.assertRaises(SystemExit) as cm:
                install_pool.plan(content.used_profiles(mission("PM100100"), STAND), {"mco": [pool]}, {})
            self.assertIn("commando.tgl not in pool mco", str(cm.exception))


def write_fst(path: Path, members: dict[str, bytes]):
    """An MC2 FastFile (stored, uncompressed members): magic, count, then 266-byte entries (offset, comp, size, hash, name)."""
    import struct
    head = 8 + 266 * len(members)
    table, body = b"", b""
    for name, data in members.items():
        table += struct.pack("<IIII", head + len(body), len(data), len(data), 0) + name.encode().ljust(250, b"\0")
        body += data
    path.write_bytes(struct.pack("<II", 0xFADDECAF, len(members)) + table + body)


class VariantTest(unittest.TestCase):
    PROFILE = ('[General]\nst Name = "COM-J"\n[LeftArm]\nuc[2] Component:0 = 1,0\n[RightTorso]\nuc[2] Component:0 = 2,0\n'
               '[Item:0]\nuc MasterID = 12\n[Item:1]\nuc MasterID = 143\n[Item:2]\nuc MasterID = 223\n')

    def test_mc1_weapons_become_an_own_variant(self):
        with tempfile.TemporaryDirectory() as d:
            objects = Path(d) / "data" / "objects"
            objects.mkdir(parents=True)
            (objects / "compbas.csv").write_text("156,EnergyWeapon,Laser\n223,Ammo,SRM2 Pack Ammo\n", encoding="ascii")
            block = [""] * 97
            block[3] = "VariantName,Commando Prime"
            base = ["", "", "MechName,Commando"] + [""] * 16 + block
            (objects / "commando.csv").write_text("\n".join(base), encoding="ascii")
            for _again in range(2):
                got = content.write_variants({"PM100100": self.PROFILE}, STAND, Path(d), Path(d))
                self.assertEqual(got, {"PM100100": {"csv": "commando", "variant": 1}})
            lines = (objects / "commando.csv").read_text(encoding="ascii").splitlines()
            self.assertEqual(lines[:113], base[:113])
            own = lines[19 + 97:]
            self.assertEqual((len(own), own[3]), (97, "VariantName,Commando COM-J MC1"))
            self.assertEqual([own[6 + i].split(",")[4] for i in (16, 22, 23, 50)], ["10", "156", "255", "223"])
            self.assertEqual(content.apply_variant_map(STAND, Path(d))["profiles"]["PM100100"]["variant"], 1)
            base[19 + 3] = "VariantName,commando com-j mc1"      # an old variant of the same name: refused
            (objects / "commando.csv").write_text("\n".join(base), encoding="ascii")
            with self.assertRaises(content.ConvertError):
                content.write_variants({"PM100100": self.PROFILE}, STAND, Path(d), Path(d))


class PartTest(unittest.TestCase):
    def test_every_heavy_autocannon_gets_the_ammo_it_fires(self):
        from tools.mc1_convert.content import MC2_PART
        fires = {109: 212, 112: 209}   # compbas.csv of MC2
        for weapon in (109, 112, 118):
            self.assertEqual(fires[MC2_PART[weapon]], MC2_PART.get(weapon + 100, weapon + 100))


class VehicleTest(unittest.TestCase):
    def test_stand_in_takes_mc1_armor_and_weapons(self):
        from tools.mc1_convert.install_pool import vehicle_fit
        sides = lambda n: "".join(f"[{s}]\nuc MaxArmorPoints = {n}\nuc CurArmorPoints = {n}\n" for s in ("Front", "Left", "Right", "Rear", "Turret"))
        items = lambda ids: "".join(f"[Item:{i}]\nuc MasterID = {m}\n" for i, m in enumerate(ids))
        head = "[InventoryInfo]\nuc NumOther = {}\nuc NumWeapons = {}\nuc NumAmmo = {}\n".format
        got = vehicle_fit(sides(22) + head(2, 3, 0) + items([1, 6, 125, 125, 124]) + "FITend\n", sides(10) + head(1, 1, 1) + items([1, 123, 223]))
        self.assertEqual(got, sides(10) + head(2, 1, 1) + items([1, 6, 124, 223]) + "FITend\n")


if __name__ == "__main__":
    unittest.main()
