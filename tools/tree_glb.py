"""GLB buffer helpers shared by the tree cookers."""
import json
import struct
from pathlib import Path

import numpy as np

COMP = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}
NCOMP = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}


def read_glb(path):
    b = Path(path).read_bytes()
    _, _, total = struct.unpack_from('<III', b, 0)
    jl, _ = struct.unpack_from('<II', b, 12)
    doc = json.loads(b[20:20 + jl])
    off = 20 + jl
    bl, _ = struct.unpack_from('<II', b, off)
    return doc, bytearray(b[off + 8:off + 8 + bl])


def write_glb(path, doc, binary):
    while len(binary) % 4:
        binary += b'\0'
    doc['buffers'][0]['byteLength'] = len(binary)
    js = json.dumps(doc, separators=(',', ':')).encode()
    js += b' ' * ((4 - len(js) % 4) % 4)
    out = struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary))
    out += struct.pack('<II', len(js), 0x4E4F534A) + js + struct.pack('<II', len(binary), 0x004E4942) + bytes(binary)
    Path(path).write_bytes(out)


def accessor(doc, binary, i):
    a = doc['accessors'][i]
    bv = doc['bufferViews'][a['bufferView']]
    dt = COMP[a['componentType']]
    nc = NCOMP[a['type']]
    start = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = bv.get('byteStride') or nc * np.dtype(dt).itemsize
    raw = np.frombuffer(bytes(binary[start:start + stride * a['count']]), dtype=np.uint8).reshape(a['count'], stride)
    return raw[:, :nc * np.dtype(dt).itemsize].copy().view(dt).reshape(a['count'], nc)
