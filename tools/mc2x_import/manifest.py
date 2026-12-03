"""
tools/mc2x_import/manifest.py -- provenance manifest + marker emission for the
MC2X importer. Stdlib only, no emoji.
"""
import csv, hashlib, json, os, subprocess
from pathlib import Path
import os as _os, sys as _sys  # noqa: E401
_sys.path.append(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), "..", "..", "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each; scripts/console_child.py)


def tool_version(): return "1.0"


MC2X_AUTHOR = "Wolfman, et al"


def credit_mc2x(metadata, mod_id=""):
    """Apply the credit from the pack's identity or MC2X compatibility dependency."""
    if (mod_id.lower().startswith("mc2x-") or mod_id.lower() == "cveg"
            or metadata.get("campaign_group") == "MC2X"
            or "mc2x-compat" in metadata.get("dependencies", [])):
        metadata["author"] = MC2X_AUTHOR


def backfill_mc2x_credit(mods):
    from tools.fs_links import is_link_or_junction

    def replace_json(path, document):
        pending = path.with_name("." + path.name + ".mc2x-credit")
        pending.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
        pending.replace(path)

    for path in sorted(Path(mods).glob("*/mod.json")):
        if is_link_or_junction(path.parent) or is_link_or_junction(path):
            continue
        try:
            original = path.read_bytes()
            metadata = json.loads(original)
        except (ValueError, UnicodeError):
            continue
        if not isinstance(metadata, dict):
            continue
        before = metadata.get("author")
        credit_mc2x(metadata, metadata.get("id") or path.parent.name)
        if before == metadata.get("author"):
            continue
        replace_json(path, metadata)
        receipt = path.parent / ".campaign-import.json"
        if receipt.is_file() and not receipt.is_symlink():
            saved = json.loads(receipt.read_bytes())
            if saved.get("files", {}).get(path.name) == hashlib.sha256(original).hexdigest():
                saved["files"][path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
                replace_json(receipt, saved)
        yield path.parent.name


def git_commit(repo_hint):
    try:
        return console_child.run_console(subprocess.run, ["git", "rev-parse", "--short", "HEAD"], cwd=repo_hint,
                              capture_output=True, text=True).stdout.strip() or "unknown"
    except Exception:
        return "unknown"


def source_fingerprint(source):
    import hashlib
    h = hashlib.sha256()
    for rel in ("data/objects/object2.pak", "tgl.fst", "mission.fst", "mc2xres.dll"):
        p = os.path.join(source, rel.replace("/", os.sep))
        h.update(rel.encode())
        h.update(str(os.path.getsize(p)).encode() if os.path.isfile(p) else b"-")
    return h.hexdigest()[:16]


def write_marker(deploy, mod_id, report):
    with open(os.path.join(deploy, "mods", mod_id, "mc2x_import_report.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)


def write_reports(deploy, stamp, report, rows):
    d = os.path.join(deploy, "mods", ".import_reports", stamp); os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "import_report.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
    with open(os.path.join(d, "import_manifest.csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f); w.writerow(["mod", "rel_path", "size", "sha256", "source"])
        w.writerows(rows)
