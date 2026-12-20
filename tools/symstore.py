#!/usr/bin/env python3
"""symstore.py -- per-build archive of the FULL pdb + exe (symstore layout) and a minidump symbolizer.

WHY: installs and releases ship a public-symbols-only PDB (link /PDBSTRIPPED, see cmake/Mc2PdbSlim.cmake); the full PDB
(types, locals, line numbers) stays here, keyed by the PDB GUID+age that the exe and every minidump record, so a dump from
any shipped build still symbolizes with file:line. Layout (the standard symsrv one, so WinDbg/cdb `srv*E:/mc2-live/crashes/symbols`
and `symchk` read it unchanged):
    <root>/<name>.pdb/<GUID><age>/<name>.pdb          full PDB (or <name>.pd_, a cab, after `pack`)
    <root>/<name>.exe/<TTTTTTTT><size>/<name>.exe     the exe, for unwinding (timestamp hex8 + SizeOfImage hex)
    <root>/_index/<GUID><age>.json                    sha, build time, pinned flag

USAGE:
  py -3 tools/symstore.py archive --exe <exe> --pdb <full.pdb> [--sha <sha>] [--pin]   # idempotent; verifies pdb GUID+age == exe
  py -3 tools/symstore.py symbolize <minidump.dmp> [--root <root>] [--frames 40]       # RIP + unwound frames with file:line
  py -3 tools/symstore.py pack [--root <root>]     # compress archived .pdb to symsrv .pd_ cabs (makecab LZX, ~5x)
  py -3 tools/symstore.py prune [--days 21]        # drop unpinned entries older than N days
  py -3 tools/symstore.py id <exe|pdb>             # print the GUID+age key
Symbolize needs only the dump and the root; it finds each module by the CodeView record inside the dump.
"""
import argparse
import ctypes
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts"))
import console_child  # noqa: E402  (windowless console children)

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


DEFAULT_ROOT = os.environ.get("MC2_SYMBOL_STORE", "E:/mc2-live/crashes/symbols")
MIN_FREE_BYTES = 30 * 2 ** 30  # lane rule: every drive stays above 30 GB free


def key_str(guid16, age):
    d1, d2, d3, d4 = struct.unpack("<IHH8s", guid16)
    return "%08X%04X%04X%s%X" % (d1, d2, d3, d4.hex().upper(), age)


def pe_info(path):
    """(timestamp, size_of_image, guid16, age, pdb_name) of a PE; guid16 is None when it has no CodeView record."""
    with open(path, "rb") as f:
        d = f.read(4096)
        lfanew = struct.unpack_from("<I", d, 0x3C)[0]
        if d[lfanew:lfanew + 4] != b"PE" + bytes(2):
            raise ValueError(f"not a PE: {path}")
        nsec = struct.unpack_from("<H", d, lfanew + 6)[0]
        ts = struct.unpack_from("<I", d, lfanew + 8)[0]
        optsize = struct.unpack_from("<H", d, lfanew + 20)[0]
        opt = lfanew + 24
        size_of_image = struct.unpack_from("<I", d, opt + 56)[0]
        dbg_rva, dbg_size = struct.unpack_from("<II", d, opt + 112 + 6 * 8)
        secs = opt + optsize
        guid, age, name = None, 0, ""
        if dbg_rva:
            off = None
            for i in range(nsec):
                _n, vsize, va, rsize, raw = struct.unpack_from("<8sIIII", d, secs + 40 * i)
                if va <= dbg_rva < va + max(vsize, rsize):
                    off = dbg_rva - va + raw
                    break
            if off is not None:
                f.seek(off)
                dd = f.read(dbg_size)
                for i in range(len(dd) // 28):
                    typ, _sz, _rva, ptr = struct.unpack_from("<12xIIII", dd, 28 * i)
                    if typ == 2:
                        f.seek(ptr)
                        cv = f.read(24 + 260)
                        if cv[:4] == b"RSDS":
                            guid = cv[4:20]
                            age = struct.unpack_from("<I", cv, 20)[0]
                            name = os.path.basename(cv[24:].split(bytes(1))[0].decode("utf-8", "replace").replace("\\", "/"))
    return ts, size_of_image, guid, age, name


def pdb_id(path):
    """(guid16, age) from the PDB info stream (MSF stream 1); the stripped and full PDB of one link share it."""
    with open(path, "rb") as f:
        sb = f.read(56)
        if not sb.startswith(b"Microsoft C/C++ MSF 7.00"):
            raise ValueError(f"not an MSF 7 pdb: {path}")
        bsize, _fb, _nb, dirbytes, _u, mapaddr = struct.unpack_from("<IIIIII", sb, 32)
        nblk = (dirbytes + bsize - 1) // bsize
        f.seek(mapaddr * bsize)
        dblocks = struct.unpack("<%dI" % nblk, f.read(4 * nblk))
        dirdata = b"".join((f.seek(b * bsize), f.read(bsize))[1] for b in dblocks)[:dirbytes]
        n = struct.unpack_from("<I", dirdata, 0)[0]
        sizes = struct.unpack_from("<%dI" % n, dirdata, 4)
        pos = 4 + 4 * n
        if sizes[0] != 0xFFFFFFFF:
            pos += 4 * ((sizes[0] + bsize - 1) // bsize)
        cnt = (sizes[1] + bsize - 1) // bsize
        blocks = struct.unpack_from("<%dI" % cnt, dirdata, pos)
        f.seek(blocks[0] * bsize)
        _ver, _sig, age = struct.unpack("<III", f.read(12))
        return f.read(16), age


def store_path(root, name, key, fname=None):
    return os.path.join(root, name, key, fname or name)


def archive(exe, pdb, root=DEFAULT_ROOT, sha="", pin=False):
    """Store the full pdb (and the exe when given) under their symstore keys. Without an exe the pdb names itself (backfilling an
    old crash folder's pdb); with one, the pdb must be the link's own (GUID+age match) or a stale pdb would poison the store."""
    pguid, page = pdb_id(pdb)
    pdb_name = os.path.basename(pdb)
    ts = size = 0
    if exe:
        ts, size, guid, age, pdb_name = pe_info(exe)
        if guid is None:
            raise SystemExit(f"symstore: {exe} has no CodeView record")
        if pguid != guid or page != age:
            raise SystemExit(f"symstore: {pdb} (GUID+age {key_str(pguid, page)}) does not match {exe} ({key_str(guid, age)}); stale PDB")
    key = key_str(pguid, page)
    os.makedirs(root, exist_ok=True)
    pdst = store_path(root, pdb_name, key)
    new = not (os.path.isfile(pdst) or os.path.isfile(pdst[:-1] + "_"))
    if new:
        free = shutil.disk_usage(root).free
        if free - os.path.getsize(pdb) < MIN_FREE_BYTES:
            raise SystemExit(f"symstore: refusing to archive, {root} drive would drop below 30 GB free ({free / 2 ** 30:.0f} GB now)")
        _copy(pdb, pdst)
    if exe:
        edst = store_path(root, os.path.basename(exe), "%08X%x" % (ts, size))
        if not os.path.isfile(edst):
            _copy(exe, edst)
    idx = os.path.join(root, "_index", key + ".json")
    rec = json.load(open(idx)) if os.path.isfile(idx) else {}
    rec.update({"key": key, "pdb": pdb_name, "exe": os.path.basename(exe) if exe else rec.get("exe", ""), "sha": sha or rec.get("sha", ""),
                "archived": rec.get("archived") or int(time.time()), "pinned": bool(pin or rec.get("pinned"))})
    os.makedirs(os.path.dirname(idx), exist_ok=True)
    json.dump(rec, open(idx, "w"), indent=1)
    print(f"[symstore] {'archived' if new else 'already archived'} {pdb_name} {key} -> {os.path.dirname(pdst)}"
          f"{'  (pinned)' if rec['pinned'] else ''}", flush=True)
    return pdst


def _copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".part"
    shutil.copyfile(src, tmp)
    os.replace(tmp, dst)


def pack(root):
    """Compress archived PDBs to .pd_ cabs (what symsrv expects); a failed makecab leaves the .pdb in place."""
    for name in os.listdir(root):
        if not name.lower().endswith(".pdb"):
            continue
        for key in os.listdir(os.path.join(root, name)):
            src = store_path(root, name, key)
            if not os.path.isfile(src):
                continue
            dst = src[:-1] + "_"
            r = subprocess.run(["makecab", "/D", "CompressionType=LZX", "/D", "CompressionMemory=21", src, dst],
                               capture_output=True, text=True, **_cc_kw(True))
            if r.returncode == 0 and os.path.isfile(dst):
                os.remove(src)
                print(f"[symstore] packed {name}/{key}: {os.path.getsize(dst) / 2 ** 20:.1f} MB", flush=True)
            else:
                print(f"[symstore] pack failed for {src}: {r.stdout[-200:]}", file=sys.stderr)


def prune(root, days):
    cutoff = time.time() - days * 86400
    idxdir = os.path.join(root, "_index")
    for fn in os.listdir(idxdir) if os.path.isdir(idxdir) else []:
        rec = json.load(open(os.path.join(idxdir, fn)))
        if rec.get("pinned") or rec.get("archived", 0) > cutoff:
            continue
        shutil.rmtree(os.path.join(root, rec["pdb"], rec["key"]), ignore_errors=True)
        os.remove(os.path.join(idxdir, fn))
        print(f"[symstore] pruned {rec['pdb']} {rec['key']}", flush=True)


def find_pdb(root, name, key, workdir):
    p = store_path(root, name, key)
    if os.path.isfile(p):
        return p
    cab = p[:-1] + "_"
    if os.path.isfile(cab):
        out = os.path.join(workdir, name)
        subprocess.run(["expand", cab, out], capture_output=True, check=True,
                       **console_child.child_kwargs(redirected=True))
        return out
    return None


# ---- minidump reading -------------------------------------------------------------------------------------------------------

class Dump:
    def __init__(self, path):
        self.d = d = open(path, "rb").read()
        sig, _v, n, dirrva = struct.unpack_from("<IIII", d, 0)
        if sig != 0x504D444D:
            raise SystemExit("not a minidump")
        self.streams = {}
        for i in range(n):
            t, size, rva = struct.unpack_from("<III", d, dirrva + 12 * i)
            self.streams[t] = (size, rva)
        self.modules = []
        if 4 in self.streams:
            base = self.streams[4][1]
            cnt = struct.unpack_from("<I", d, base)[0]
            for i in range(cnt):
                o = base + 4 + 108 * i
                addr, size, _ck, ts, nrva = struct.unpack_from("<QIIII", d, o)
                cvsize, cvrva = struct.unpack_from("<II", d, o + 76)
                ln = struct.unpack_from("<I", d, nrva)[0]
                name = d[nrva + 4:nrva + 4 + ln].decode("utf-16le")
                guid = age = None
                if cvsize >= 24 and d[cvrva:cvrva + 4] == b"RSDS":
                    guid = d[cvrva + 4:cvrva + 20]
                    age = struct.unpack_from("<I", d, cvrva + 20)[0]
                    pdbname = os.path.basename(d[cvrva + 24:cvrva + cvsize].split(b"\0")[0].decode("utf-8", "replace").replace("\\", "/"))
                else:
                    pdbname = ""
                self.modules.append(dict(base=addr, size=size, ts=ts, name=name, guid=guid, age=age, pdb=pdbname))
        self.mem = []  # (start, bytes offset, size)
        if 5 in self.streams:
            base = self.streams[5][1]
            cnt = struct.unpack_from("<I", d, base)[0]
            for i in range(cnt):
                start, size, rva = struct.unpack_from("<QII", d, base + 4 + 16 * i)
                self.mem.append((start, rva, size))
        if 9 in self.streams:
            base = self.streams[9][1]
            cnt, rva = struct.unpack_from("<QQ", d, base)
            for i in range(cnt):
                start, size = struct.unpack_from("<QQ", d, base + 16 + 16 * i)
                self.mem.append((start, rva, size))
                rva += size
        list(self._threads())  # thread stacks are memory too (ThreadList stack descriptors)
        self.exc = None
        if 6 in self.streams:
            o = self.streams[6][1]
            tid, = struct.unpack_from("<I", d, o)
            code, = struct.unpack_from("<I", d, o + 8)
            addr, = struct.unpack_from("<Q", d, o + 24)
            csize, crva = struct.unpack_from("<II", d, o + 160)
            self.exc = dict(tid=tid, code=code, addr=addr, ctx=crva if csize >= 0x100 else 0)
        self.ctx = {}
        if self.exc and self.exc["ctx"]:
            c = self.exc["ctx"]
            for nm, off in (("rax", 0x78), ("rcx", 0x80), ("rdx", 0x88), ("rbx", 0x90), ("rsp", 0x98), ("rbp", 0xA0), ("rsi", 0xA8),
                            ("rdi", 0xB0), ("rip", 0xF8)):
                self.ctx[nm] = struct.unpack_from("<Q", d, c + off)[0]

    def _threads(self):
        if 3 in self.streams:
            base = self.streams[3][1]
            cnt = struct.unpack_from("<I", self.d, base)[0]
            for i in range(cnt):
                o = base + 4 + 48 * i
                tid, = struct.unpack_from("<I", self.d, o)
                start, size, rva = struct.unpack_from("<QII", self.d, o + 24)
                self.mem.append((start, rva, size))
                yield tid, start, size
        return

    def read(self, addr, n):
        for start, rva, size in self.mem:
            if start <= addr and addr + n <= start + size:
                return self.d[rva + addr - start:rva + addr - start + n]
        return None

    def read_upto(self, addr, n):
        """Read up to n bytes at addr, following adjacent captured ranges; stops at the first gap."""
        out = b""
        while len(out) < n:
            cur = addr + len(out)
            for start, rva, size in self.mem:
                if start <= cur < start + size:
                    take = min(n - len(out), start + size - cur)
                    out += self.d[rva + cur - start:rva + cur - start + take]
                    break
            else:
                break
        return out

    def module_at(self, addr):
        for m in self.modules:
            if m["base"] <= addr < m["base"] + m["size"]:
                return m
        return None


# ---- dbghelp ----------------------------------------------------------------------------------------------------------------

class SymInfo(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wintypes.ULONG), ("TypeIndex", wintypes.ULONG), ("Reserved", ctypes.c_uint64 * 2),
                ("Index", wintypes.ULONG), ("Size", wintypes.ULONG), ("ModBase", ctypes.c_uint64), ("Flags", wintypes.ULONG),
                ("Value", ctypes.c_uint64), ("Address", ctypes.c_uint64), ("Register", wintypes.ULONG), ("Scope", wintypes.ULONG),
                ("Tag", wintypes.ULONG), ("NameLen", wintypes.ULONG), ("MaxNameLen", wintypes.ULONG), ("Name", ctypes.c_wchar * 512)]


class LineInfo(ctypes.Structure):
    _fields_ = [("SizeOfStruct", wintypes.DWORD), ("Key", ctypes.c_void_p), ("LineNumber", wintypes.DWORD),
                ("FileName", wintypes.LPWSTR), ("Address", ctypes.c_uint64)]


def symbolize(dump_path, root, max_frames=40):
    dump = Dump(dump_path)
    if not dump.exc or not dump.ctx:
        raise SystemExit("dump has no exception context")
    dh = ctypes.WinDLL("dbghelp.dll", use_last_error=True)
    for fn, res, args in (("SymInitializeW", wintypes.BOOL, [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.BOOL]),
                          ("SymSetOptions", wintypes.DWORD, [wintypes.DWORD]),
                          ("SymSetSearchPathW", wintypes.BOOL, [wintypes.HANDLE, wintypes.LPCWSTR]),
                          ("SymLoadModuleExW", ctypes.c_uint64, [wintypes.HANDLE, wintypes.HANDLE, wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_uint64,
                                                                  wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]),
                          ("SymFromAddrW", wintypes.BOOL, [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(SymInfo)]),
                          ("SymGetLineFromAddrW64", wintypes.BOOL, [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(LineInfo)])):
        f = getattr(dh, fn)
        f.restype, f.argtypes = res, args
    proc = wintypes.HANDLE(0x4D43)  # any unique token: dbghelp only uses it as a key
    dh.SymSetOptions(0x2 | 0x10 | 0x4 | 0x800000)  # UNDNAME | LOAD_LINES | DEFERRED_LOADS | NO_PROMPTS (0x80000 is AUTO_PUBLICS)
    if not dh.SymInitializeW(proc, None, False):
        raise SystemExit("SymInitialize failed")
    work = tempfile.mkdtemp(prefix="symstore-")
    loaded = {}
    missing = []
    out = []
    try:
        for m in dump.modules:
            if m["guid"] is None:
                continue
            key = key_str(m["guid"], m["age"])
            pdb = find_pdb(root, m["pdb"], key, work) if m["pdb"] else None
            if not pdb:
                missing.append(os.path.basename(m["name"]))
                continue
            ok = dh.SymLoadModuleExW(proc, None, pdb, os.path.splitext(os.path.basename(m["name"]))[0], m["base"], m["size"], None, 0)
            loaded[m["base"]] = (m, pdb, bool(ok))

        def frame_text(addr, is_return):
            a = addr - 1 if is_return else addr
            m = dump.module_at(a)
            if m is None:
                return f"{addr:#018x}  (unknown module)"
            mn = os.path.basename(m["name"])
            if m["base"] not in loaded:
                return f"{addr:#018x}  {mn}+{addr - m['base']:#x}"
            si = SymInfo()
            si.SizeOfStruct, si.MaxNameLen = 88, 512
            disp = ctypes.c_uint64(0)
            if not dh.SymFromAddrW(proc, a, ctypes.byref(disp), ctypes.byref(si)):
                return f"{addr:#018x}  {mn}+{addr - m['base']:#x}"
            line = LineInfo()
            line.SizeOfStruct = ctypes.sizeof(LineInfo)
            ld = wintypes.DWORD(0)
            loc = ""
            if dh.SymGetLineFromAddrW64(proc, a, ctypes.byref(ld), ctypes.byref(line)):
                loc = f"  [{line.FileName}:{line.LineNumber}]"
            # scan candidates must land in code: a function (SymTagFunction 5), or a public symbol that is not a string literal
            if is_return and not (si.Tag == 5 or (si.Tag == 10 and not si.Name.startswith("`"))):
                return None
            return f"{addr:#018x}  {mn}!{si.Name}+{disp.value:#x}{loc}"

        if not loaded:
            out.append("no module in the dump has an archived pdb under " + root)
        out.append(f"exception {dump.exc['code']:#010x} at {dump.exc['addr']:#018x}, thread {dump.exc['tid']}")
        out.append("frames (rip, then stack scan: return-address candidates found on the stack, nearest first):")
        out.append("  #0  " + frame_text(dump.ctx["rip"], False))
        rsp = dump.ctx["rsp"]
        stack = dump.read_upto(rsp, 0x2000)
        n = 1
        seen = {dump.ctx["rip"]}
        for i in range(0, len(stack) - 7, 8):
            v = struct.unpack_from("<Q", stack, i)[0]
            m = dump.module_at(v)
            if m is None or m["base"] not in loaded or v in seen:
                continue
            seen.add(v)
            text = frame_text(v, True)
            if text is None:
                continue
            out.append(f"  #{n:<2} " + text + f"   (rsp+{i:#x})")
            n += 1
            if n >= max_frames:
                break
        out.append(f"({len(missing)} modules without an archived pdb: system DLLs, not ours)")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return "\n".join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("archive")
    a.add_argument("--exe", default="", help="optional: also store the exe and require its GUID+age to match the pdb")
    a.add_argument("--pdb", required=True)
    a.add_argument("--sha", default="")
    a.add_argument("--pin", action="store_true")
    a.add_argument("--root", default=DEFAULT_ROOT)
    s = sub.add_parser("symbolize")
    s.add_argument("dump")
    s.add_argument("--root", default=DEFAULT_ROOT)
    s.add_argument("--frames", type=int, default=40)
    p = sub.add_parser("pack")
    p.add_argument("--root", default=DEFAULT_ROOT)
    r = sub.add_parser("prune")
    r.add_argument("--root", default=DEFAULT_ROOT)
    r.add_argument("--days", type=int, default=21)
    i = sub.add_parser("id")
    i.add_argument("file")
    args = ap.parse_args(argv)
    if args.cmd == "archive":
        archive(args.exe, args.pdb, args.root, args.sha, args.pin)
    elif args.cmd == "symbolize":
        print(symbolize(args.dump, args.root, args.frames))
    elif args.cmd == "pack":
        pack(args.root)
    elif args.cmd == "prune":
        prune(args.root, args.days)
    elif args.cmd == "id":
        if args.file.lower().endswith(".pdb"):
            print(key_str(*pdb_id(args.file)))
        else:
            _ts, _sz, g, age, name = pe_info(args.file)
            print(key_str(g, age), name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
