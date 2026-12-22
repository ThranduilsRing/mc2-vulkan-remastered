"""#VBD container reader with the LZW entry codec.

Every name, size, offset and table code is untrusted input: any mismatch raises
VbdError. Entries whose bytes start with `secure` or `mektek` are encrypted; they
are reported as Encrypted (checked before decompression) and never decoded.
"""
import struct
from dataclasses import dataclass

MAX_ENTRY = 1 << 28
ENCRYPTED_MARKERS = (b"secure", b"mektek")


class VbdError(ValueError):
    pass


@dataclass(frozen=True)
class Encrypted:
    marker: str


@dataclass(frozen=True)
class Entry:
    name: str
    size: int
    packed: int
    offset: int  # absolute file offset of the entry bytes
    ident: int


def lzw_decode(data, expected):
    """LSB-first codes, 9..12 bits; 256 clear, 257 end; first free 258; no early change."""
    if expected > MAX_ENTRY:
        raise VbdError("oversized entry")
    out = bytearray()
    table = None
    width = 9
    nxt = 258
    prev = None
    acc = 0
    nbits = 0
    pos = 0
    n = len(data)
    ended = False
    while True:
        while nbits < width and pos < n:
            acc |= data[pos] << nbits
            pos += 1
            nbits += 8
        if nbits < width:
            break
        code = acc & ((1 << width) - 1)
        acc >>= width
        nbits -= width
        if code == 256:
            table = {}
            width = 9
            nxt = 258
            prev = None
            continue
        if code == 257:
            ended = True
            break
        if prev is None:
            if code > 255:
                raise VbdError("bad first code after clear")
            cur = bytes((code,))
        else:
            if code < 256:
                cur = bytes((code,))
            elif code in table:
                cur = table[code]
            elif code == nxt:
                cur = prev + prev[:1]
            else:
                raise VbdError("LZW code %d beyond table %d" % (code, nxt))
            if nxt < 4096:
                table[nxt] = prev + cur[:1]
                nxt += 1
                if nxt >= (1 << width) and width < 12:
                    width += 1
        if table is None:
            raise VbdError("data before first clear code")
        out += cur
        if len(out) > expected:
            raise VbdError("LZW output exceeds listed size")
        prev = cur
    if len(out) != expected:
        raise VbdError("LZW output %d != listed size %d (ended=%s)" % (len(out), expected, ended))
    return bytes(out)


def lzw_encode(data):
    """Reference encoder (used by tests): clear at start, width growth, freeze at 12 bits."""
    out = bytearray()
    acc = 0
    nbits = 0
    width = 9

    def put(code):
        nonlocal acc, nbits
        acc |= code << nbits
        nbits += width
        while nbits >= 8:
            out.append(acc & 255)
            acc >>= 8
            nbits -= 8

    put(256)
    table = {}
    nxt = 258
    w = b""
    for b in data:
        wc = w + bytes((b,))
        if len(wc) == 1 or wc in table:
            w = wc
            continue
        put(w[0] if len(w) == 1 else table[w])
        if nxt < 4096:
            table[wc] = nxt
            nxt += 1
            if nxt - 1 >= (1 << width) and width < 12:  # the decoder's table lags one entry
                width += 1
        w = bytes((b,))
    if w:
        put(w[0] if len(w) == 1 else table[w])
        if nxt >= (1 << width) and width < 12:
            width += 1
    put(257)
    if nbits:
        out.append(acc & 255)
    return bytes(out)


class Vbd:
    def __init__(self, data):
        self.data = data
        if len(data) < 20 or data[:4] != b"#VBD":
            raise VbdError("not a #VBD file")
        ver, flags, dir_end, c1, c2 = struct.unpack_from("<IIIHH", data, 4)
        if ver != 4 or c1 != c2:
            raise VbdError("unexpected header %r" % ((ver, flags, c1, c2),))
        if dir_end > len(data) or dir_end < 20:
            raise VbdError("directory end outside file")
        self.entries = []
        pos = 20
        for _ in range(c1):
            if pos + 23 > dir_end:
                raise VbdError("directory entry past directory end")
            _ft, size, packed, off, ident, nl = struct.unpack_from("<QIIIHB", data, pos)
            pos += 23
            if pos + nl > dir_end:
                raise VbdError("name past directory end")
            raw = data[pos:pos + nl]
            pos += nl
            try:
                name = raw.decode("latin-1")
            except UnicodeDecodeError:
                raise VbdError("bad name")
            if "\x00" in name:
                raise VbdError("NUL in name")
            start = dir_end + off
            if size > MAX_ENTRY or packed > size or start + packed > len(data):
                raise VbdError("entry %r out of bounds" % name)
            self.entries.append(Entry(name, size, packed, start, ident))
        if pos != dir_end:
            raise VbdError("directory does not end at dirEnd")
        self.by_name = {}
        for e in self.entries:
            self.by_name.setdefault(e.name.lower(), e)

    def raw(self, e):
        return self.data[e.offset:e.offset + e.packed]

    def read(self, e):
        """Entry bytes, or Encrypted. Raises VbdError on any mismatch."""
        if isinstance(e, str):
            e = self.by_name[e.lower()]
        raw = self.raw(e)
        for m in ENCRYPTED_MARKERS:
            if raw.startswith(m):
                return Encrypted(m.decode())
        if e.packed == e.size:
            return raw
        return lzw_decode(raw, e.size)


def open_vbd(path):
    with open(path, "rb") as f:
        return Vbd(f.read())
