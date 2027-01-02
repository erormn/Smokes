#!/usr/bin/env python3
"""
Extracts Rubikon collision geometry (meshes + convex hulls) from a CS2 map .vpk
(maps/<map>/world_physics.vmdl_c -> PHYS KV3 v5 block) and builds a .s2mg file
via SmokeFishMapBuilder.exe.
"""

import argparse
import os
import struct
import subprocess
import sys
import numpy as np
import zstandard as zstd

# CS2 competitive defusal map pool (Active Duty + Reserve).
COMPETITIVE_MAP_POOL = (
    "de_ancient",
    "de_anubis",
    "de_dust2",
    "de_inferno",
    "de_mirage",
    "de_nuke",
    "de_overpass",
    "de_train",
    "de_vertigo",
)

DEFAULT_CS2_MAPS_DIRS = (
    r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\maps",
    r"D:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\maps",
    r"E:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo\maps",
)


def read_cstr(f):
    b = bytearray()
    while True:
        c = f.read(1)
        if not c or c == b"\x00":
            return b.decode("utf-8", "replace")
        b.extend(c)


def extract_phys_block_from_vpk(vpk_path: str) -> bytes:
    with open(vpk_path, "rb") as f:
        sig, ver, tree_sz = struct.unpack("<III", f.read(12))
        if sig != 0x55AA1234:
            raise ValueError(f"Not a VPK file: {vpk_path}")
        hdr_sz = 28 if ver == 2 else 12
        if ver == 2:
            f.read(16)

        target = None
        while True:
            ext = read_cstr(f)
            if not ext:
                break
            while True:
                path = read_cstr(f)
                if not path:
                    break
                while True:
                    name = read_cstr(f)
                    if not name:
                        break
                    crc, preload, arch, off, sz, term = struct.unpack("<IHHIIH", f.read(18))
                    if preload:
                        f.seek(preload, 1)
                    if name == "world_physics" and ext == "vmdl_c":
                        target = (hdr_sz + tree_sz + off, sz)
        if target is None:
            raise RuntimeError(f"world_physics.vmdl_c not found in {vpk_path}")

        f.seek(target[0])
        vres_hdr = f.read(1024)
        fsz, hver, rver, blk_off, blk_cnt = struct.unpack("<IHHII", vres_hdr[:16])
        pos = 8 + blk_off
        for _ in range(blk_cnt):
            btype = vres_hdr[pos : pos + 4].decode("ascii", "replace")
            boff, bsz = struct.unpack("<II", vres_hdr[pos + 4 : pos + 12])
            abs_off = pos + 4 + boff
            if btype == "PHYS":
                f.seek(target[0] + abs_off)
                return f.read(bsz)
            pos += 12
        raise RuntimeError("PHYS block not found in world_physics.vmdl_c")


class BufferLane:
    def __init__(self, b1: memoryview, b2: memoryview, b4: memoryview, b8: memoryview):
        self.b1, self.p1 = b1, 0
        self.b2, self.p2 = b2, 0
        self.b4, self.p4 = b4, 0
        self.b8, self.p8 = b8, 0

    def u8(self):
        v = self.b1[self.p1]
        self.p1 += 1
        return v

    def i32(self):
        v = struct.unpack_from("<i", self.b4, self.p4)[0]
        self.p4 += 4
        return v

    def u32(self):
        v = struct.unpack_from("<I", self.b4, self.p4)[0]
        self.p4 += 4
        return v

    def f32(self):
        v = struct.unpack_from("<f", self.b4, self.p4)[0]
        self.p4 += 4
        return v

    def i64(self):
        v = struct.unpack_from("<q", self.b8, self.p8)[0]
        self.p8 += 8
        return v

    def u64(self):
        v = struct.unpack_from("<Q", self.b8, self.p8)[0]
        self.p8 += 8
        return v

    def f64(self):
        v = struct.unpack_from("<d", self.b8, self.p8)[0]
        self.p8 += 8
        return v


def align(off: int, n: int) -> int:
    return (off + (n - 1)) & ~(n - 1)


def parse_kv3_v5(raw: bytes):
    if raw[:4] != b"\x053VK":
        raise ValueError(f"Unsupported KV3 magic: {raw[:4]!r}")
    comp_method = struct.unpack_from("<I", raw, 20)[0]
    if comp_method != 2:
        raise ValueError(f"Expected Zstd (2), got {comp_method}")

    c_b1 = struct.unpack_from("<I", raw, 28)[0]
    c_b4 = struct.unpack_from("<I", raw, 32)[0]
    c_b8 = struct.unpack_from("<I", raw, 36)[0]
    c_types = struct.unpack_from("<I", raw, 40)[0]
    # 44: u16 countObjects, 46: u16 countArrays
    # 48: uncompTotal, 52: compTotal
    c_blocks = struct.unpack_from("<I", raw, 56)[0]
    sz_blobs = struct.unpack_from("<I", raw, 60)[0]
    c_b2 = struct.unpack_from("<I", raw, 64)[0]
    # 68: szBlockCompSizes
    sz_u1, sz_c1, sz_u2, sz_c2 = struct.unpack_from("<4I", raw, 72)
    c_b1_2, c_b2_2, c_b4_2, c_b8_2 = struct.unpack_from("<4I", raw, 88)
    # 104: countNodes
    c_obj_2 = struct.unpack_from("<I", raw, 108)[0]

    dctx = zstd.ZstdDecompressor()
    off1 = 120
    off2 = off1 + sz_c1
    off3 = off2 + sz_c2

    buf1 = memoryview(dctx.decompress(raw[off1:off2], max_output_size=sz_u1 + 1024))
    buf2 = memoryview(dctx.decompress(raw[off2:off3], max_output_size=sz_u2 + 1024))

    # Slice Buffer 1 (auxiliary: strings + aux lanes)
    o = 0
    b1_1 = buf1[o : o + c_b1]
    o += c_b1
    if c_b2 > 0:
        o = align(o, 2)
        b2_1 = buf1[o : o + c_b2 * 2]
        o += c_b2 * 2
    else:
        b2_1 = memoryview(b"")
    if c_b4 > 0:
        o = align(o, 4)
        b4_1 = buf1[o : o + c_b4 * 4]
        o += c_b4 * 4
    else:
        b4_1 = memoryview(b"")
    if c_b8 > 0:
        o = align(o, 8)
        b8_1 = buf1[o : o + c_b8 * 8]
        o += c_b8 * 8
    else:
        b8_1 = memoryview(b"")

    count_strings = struct.unpack_from("<i", b4_1, 0)[0]
    b4_1 = b4_1[4:]
    b1_1_bytes = b1_1.tobytes()
    strings = []
    sp = 0
    for _ in range(count_strings):
        end = b1_1_bytes.index(0, sp)
        strings.append(b1_1_bytes[sp:end].decode("utf-8", "replace"))
        sp = end + 1
    b1_1 = b1_1[sp:]
    aux = BufferLane(b1_1, b2_1, b4_1, b8_1)

    # Slice Buffer 2 (main values + types + blob sizes)
    o = c_obj_2 * 4
    obj_lengths = struct.unpack_from(f"<{c_obj_2}i", buf2, 0)
    obj_idx = 0

    b1_2 = buf2[o : o + c_b1_2]
    o += c_b1_2
    if c_b2_2 > 0:
        o = align(o, 2)
        b2_2 = buf2[o : o + c_b2_2 * 2]
        o += c_b2_2 * 2
    else:
        b2_2 = memoryview(b"")
    if c_b4_2 > 0:
        o = align(o, 4)
        b4_2 = buf2[o : o + c_b4_2 * 4]
        o += c_b4_2 * 4
    else:
        b4_2 = memoryview(b"")
    if c_b8_2 > 0:
        o = align(o, 8)
        b8_2 = buf2[o : o + c_b8_2 * 8]
        o += c_b8_2 * 8
    else:
        b8_2 = memoryview(b"")
    main = BufferLane(b1_2, b2_2, b4_2, b8_2)

    types = buf2[o : o + c_types]
    o += c_types
    type_idx = 0

    blobs = []
    if c_blocks > 0:
        blob_lens = struct.unpack_from(f"<{c_blocks}i", buf2, o)
        blob_stream = raw[off3:-4] if raw[-4:] == b"\x00\xdd\xee\xff" else raw[off3:]
        all_blobs = dctx.decompressobj().decompress(blob_stream)
        bp = 0
        for bl in blob_lens:
            blobs.append(all_blobs[bp : bp + bl])
            bp += bl
    blob_idx = 0

    def read_type():
        nonlocal type_idx
        t = types[type_idx]
        type_idx += 1
        if t & 0x80:
            # has flag byte
            _flag = types[type_idx]
            type_idx += 1
            t &= 0x7F
        return t

    def read_val(t, lane: BufferLane):
        nonlocal obj_idx, blob_idx
        if t == 1:  # NULL
            return None
        elif t == 2:  # BOOLEAN
            return lane.u8() != 0
        elif t == 3:  # INT64
            return lane.i64()
        elif t == 4:  # UINT64
            return lane.u64()
        elif t == 5:  # DOUBLE
            return lane.f64()
        elif t == 6:  # STRING
            idx = lane.i32()
            return strings[idx] if idx >= 0 else ""
        elif t == 7:  # BINARY_BLOB
            b = blobs[blob_idx]
            blob_idx += 1
            return b
        elif t == 8:  # ARRAY
            n = lane.i32()
            return [read_val(read_type(), main) for _ in range(n)]
        elif t == 9:  # OBJECT
            n = obj_lengths[obj_idx]
            obj_idx += 1
            d = {}
            for _ in range(n):
                k_idx = main.i32()
                k = strings[k_idx] if k_idx >= 0 else ""
                d[k] = read_val(read_type(), main)
            return d
        elif t == 10:  # ARRAY_TYPED
            n = main.i32()
            sub_t = read_type()
            return [read_val(sub_t, main) for _ in range(n)]
        elif t == 11:  # INT32
            return lane.i32()
        elif t == 12:  # UINT32
            return lane.u32()
        elif t == 13:  # BOOLEAN_TRUE
            return True
        elif t == 14:  # BOOLEAN_FALSE
            return False
        elif t == 15:  # INT64_ZERO
            return 0
        elif t == 16:  # INT64_ONE
            return 1
        elif t == 17:  # DOUBLE_ZERO
            return 0.0
        elif t == 18:  # DOUBLE_ONE
            return 1.0
        elif t == 19:  # FLOAT
            return lane.f32()
        elif t == 20:  # INT16
            v = struct.unpack_from("<h", lane.b2, lane.p2)[0]
            lane.p2 += 2
            return v
        elif t == 21:  # UINT16
            v = struct.unpack_from("<H", lane.b2, lane.p2)[0]
            lane.p2 += 2
            return v
        elif t == 22:  # INT8
            v = struct.unpack_from("<b", lane.b1, lane.p1)[0]
            lane.p1 += 1
            return v
        elif t == 23:  # UINT8
            return lane.u8()
        elif t == 24:  # ARRAY_TYPE_BYTE_LENGTH
            n = main.u8()
            sub_t = read_type()
            return [read_val(sub_t, main) for _ in range(n)]
        elif t == 25:  # ARRAY_TYPE_AUXILIARY_BUFFER
            n = main.u8()
            sub_t = read_type()
            return [read_val(sub_t, aux) for _ in range(n)]
        elif t == 26:  # UINT32_ZERO
            return 0
        elif t == 27:  # UINT32_ONE
            return 1
        else:
            raise ValueError(f"Unknown KV3 type {t} at type_idx={type_idx - 1}")

    root_t = read_type()
    return read_val(root_t, main)


def extract_triangles_from_phys(root: dict):
    all_verts = []
    all_indices = []
    v_offset = 0

    col_attrs = root.get("m_collisionAttributes", [])
    def is_solid_attr(attr_idx: int) -> bool:
        if attr_idx < 0 or attr_idx >= len(col_attrs):
            return True
        ca = col_attrs[attr_idx]
        group = str(ca.get("m_CollisionGroupString", "")).lower()
        interact_as = {str(s).lower() for s in (ca.get("m_InteractAsStrings") or [])}
        # Skip non-grenade-solid volumes (playerclip, npcclip, sky, trigger, ladder, water)
        if group in ("trigger", "ladder", "water", "sky", "playerclip"):
            return False
        if interact_as & {"playerclip", "npcclip", "sky", "trigger", "ladder", "water"}:
            return False
        return True

    parts = root.get("m_parts", [])
    mesh_count = 0
    hull_count = 0

    for part in parts:
        shape = part.get("m_rnShape", {})

        # 1. Triangle meshes
        for m in shape.get("m_meshes", []):
            if not is_solid_attr(m.get("m_nCollisionAttributeIndex", -1)):
                continue
            rm = m.get("m_Mesh", {})
            v_blob = rm.get("m_Vertices", b"")
            t_blob = rm.get("m_Triangles", b"")
            if not v_blob or not t_blob:
                continue
            verts = np.frombuffer(v_blob, dtype=np.float32).reshape(-1, 3)
            tris = np.frombuffer(t_blob, dtype=np.uint32).reshape(-1, 3)
            all_verts.append(verts)
            all_indices.append(tris + v_offset)
            v_offset += len(verts)
            mesh_count += 1

        # 2. Convex hulls
        for h in shape.get("m_hulls", []):
            if not is_solid_attr(h.get("m_nCollisionAttributeIndex", -1)):
                continue
            rh = h.get("m_Hull", {})
            v_blob = rh.get("m_VertexPositions", b"")
            if not isinstance(v_blob, (bytes, bytearray)) or len(v_blob) == 0 or (len(v_blob) % 12) != 0:
                v_blob = rh.get("m_Vertices", b"")
            f_blob = rh.get("m_Faces", b"")
            e_blob = rh.get("m_Edges", b"")
            if not isinstance(v_blob, (bytes, bytearray)) or len(v_blob) < 36 or (len(v_blob) % 12) != 0 or not f_blob or not e_blob:
                continue
            verts = np.frombuffer(v_blob, dtype=np.float32).reshape(-1, 3)
            edges = np.frombuffer(e_blob, dtype=np.uint8).reshape(-1, 4)  # next, twin, origin, face
            faces = np.frombuffer(f_blob, dtype=np.uint8)
            hull_tris = []
            for start_edge in faces:
                e = int(start_edge)
                v0 = int(edges[e, 2])
                e = int(edges[e, 0])
                v_prev = int(edges[e, 2])
                e = int(edges[e, 0])
                guard = 0
                while e != int(start_edge) and guard < 64:
                    v_cur = int(edges[e, 2])
                    hull_tris.append((v0 + v_offset, v_prev + v_offset, v_cur + v_offset))
                    v_prev = v_cur
                    e = int(edges[e, 0])
                    guard += 1
            if hull_tris:
                all_verts.append(verts)
                all_indices.append(np.array(hull_tris, dtype=np.uint32))
                v_offset += len(verts)
                hull_count += 1

    if not all_verts:
        raise RuntimeError("No collision triangles extracted!")

    verts_arr = np.ascontiguousarray(np.vstack(all_verts), dtype=np.float32)
    idx_arr = np.ascontiguousarray(np.vstack(all_indices).reshape(-1), dtype=np.uint32)
    print(f"Extracted {mesh_count} meshes + {hull_count} hulls -> {len(verts_arr)} verts, {len(idx_arr)//3} tris")
    return verts_arr, idx_arr


def find_default_builder() -> str:
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    candidates = (
        os.path.join(repo_root, "build", "x64-release", "Release", "SmokeFishMapBuilder.exe"),
        os.path.join(repo_root, "build", "x64-debug", "Debug", "SmokeFishMapBuilder.exe"),
    )
    for path in candidates:
        if os.path.exists(path):
            return path
    return candidates[0]


def find_cs2_maps_dir() -> str:
    for path in DEFAULT_CS2_MAPS_DIRS:
        if os.path.isdir(path):
            return path
    return DEFAULT_CS2_MAPS_DIRS[0]


def export_map(vpk_path: str, out_s2mg: str, builder: str) -> None:
    phys = extract_phys_block_from_vpk(vpk_path)
    root = parse_kv3_v5(phys)
    verts, indices = extract_triangles_from_phys(root)

    raw_path = out_s2mg + ".raw"
    os.makedirs(os.path.dirname(os.path.abspath(out_s2mg)), exist_ok=True)
    with open(raw_path, "wb") as f:
        f.write(struct.pack("<II", len(verts), len(indices)))
        f.write(verts.tobytes())
        f.write(indices.tobytes())

    try:
        subprocess.run([builder, raw_path, out_s2mg], check=True)
    finally:
        if os.path.exists(raw_path):
            os.remove(raw_path)


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "--competitive":
        parser = argparse.ArgumentParser(
            prog="ExportMap.py --competitive",
            description="Batch-export the CS2 competitive map pool to .s2mg files.",
        )
        parser.add_argument("--competitive", action="store_true", help="Export all competitive maps.")
        parser.add_argument("--cs2-maps", default=find_cs2_maps_dir(), help="Path to CS2 game/csgo/maps directory.")
        parser.add_argument(
            "--out-dir",
            default=os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "maps")),
            help="Output directory for .s2mg files.",
        )
        parser.add_argument("--builder", default=find_default_builder(), help="Path to SmokeFishMapBuilder.exe.")
        args = parser.parse_args()

        exported, skipped = 0, 0
        for map_name in COMPETITIVE_MAP_POOL:
            vpk_path = os.path.join(args.cs2_maps, f"{map_name}.vpk")
            if not os.path.exists(vpk_path):
                print(f"[SKIP] {map_name}: {vpk_path} not found")
                skipped += 1
                continue
            out_s2mg = os.path.join(args.out_dir, f"{map_name}.s2mg")
            print(f"[EXPORT] {map_name} -> {out_s2mg}")
            export_map(vpk_path, out_s2mg, args.builder)
            exported += 1
        print(f"Done: {exported} exported, {skipped} skipped (pool={len(COMPETITIVE_MAP_POOL)}).")
        return

    if len(sys.argv) < 3:
        print("Usage:")
        print("  ExportMap.py <map.vpk> <output.s2mg> [SmokeFishMapBuilder.exe]")
        print("  ExportMap.py --competitive [--cs2-maps <dir>] [--out-dir <dir>] [--builder <exe>]")
        sys.exit(1)

    vpk_path = sys.argv[1]
    out_s2mg = sys.argv[2]
    builder = sys.argv[3] if len(sys.argv) >= 4 else find_default_builder()
    export_map(vpk_path, out_s2mg, builder)


if __name__ == "__main__":
    main()
