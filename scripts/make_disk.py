#!/usr/bin/env python3
"""Create a clean raw FAT32 disk image (goros_disk.img) seeded from goros_data/."""

import os
import struct
import sys

SECTOR_SIZE = 512
TOTAL_MB = 64
TOTAL_SECTORS = (TOTAL_MB * 1024 * 1024) // SECTOR_SIZE  # 131072
RESERVED_SECTORS = 32
NUM_FATS = 2
SECTORS_PER_CLUSTER = 1
ROOT_CLUSTER = 2

# Compute FAT32 size: (TOTAL - RESERVED - 2 * fat_size) / spc clusters, each 4 bytes
fat_size = 1008  # 1008 * 128 = 129024 entries > 129024 data sectors
data_sectors = TOTAL_SECTORS - RESERVED_SECTORS - NUM_FATS * fat_size
total_clusters = data_sectors // SECTORS_PER_CLUSTER
CLUSTER_SIZE = SECTORS_PER_CLUSTER * SECTOR_SIZE
FAT_EOC = 0x0FFFFFFF


def lfn_checksum(short_name: bytes) -> int:
    s = 0
    for b in short_name:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def make_short_name(name: str, used: set, is_dir: bool = False) -> bytes:
    # Try simple uppercase 8.3 if ASCII and short; else generate unique alias
    if not is_dir and "." in name:
        base, ext = name.rsplit(".", 1)
    else:
        base, ext = name, ""

    clean_base = "".join(c for c in base.upper() if c.isascii() and (c.isalnum() or c in "_-"))
    clean_ext = "".join(c for c in ext.upper() if c.isascii() and c.isalnum())[:3]

    if (
        len(clean_base) >= 1
        and len(clean_base) <= 8
        and clean_base == base.upper()
        and clean_ext == ext.upper()
        and " " not in name
        and name.isascii()
    ):
        cand = clean_base.ljust(8).encode("ascii") + clean_ext.ljust(3).encode("ascii")
        if cand not in used:
            used.add(cand)
            return cand

    for i in range(1, 0xFFFF):
        prefix = (clean_base[:2] or "GR").ljust(2, "X")
        cand = f"{prefix}{i:04X}X".ljust(8)[:8].encode("ascii") + clean_ext.ljust(3).encode("ascii")
        if cand not in used:
            used.add(cand)
            return cand
    raise RuntimeError("No free 8.3 short name")


def encode_lfn_entries(name: str, short_name: bytes) -> list[bytes]:
    utf16 = list(name.encode("utf-16le"))
    units = struct.unpack(f"<{len(utf16)//2}H", bytes(utf16))
    units = list(units) + [0]
    while len(units) % 13 != 0:
        units.append(0xFFFF)

    num_parts = len(units) // 13
    csum = lfn_checksum(short_name)
    entries = []
    for part in range(num_parts, 0, -1):
        order = part | (0x40 if part == num_parts else 0)
        chunk = units[(part - 1) * 13 : part * 13]
        raw = bytearray(32)
        raw[0] = order
        raw[11] = 0x0F
        raw[12] = 0
        raw[13] = csum
        raw[26:28] = b"\x00\x00"
        struct.pack_into("<5H", raw, 1, *chunk[0:5])
        struct.pack_into("<6H", raw, 14, *chunk[5:11])
        struct.pack_into("<2H", raw, 28, *chunk[11:13])
        entries.append(bytes(raw))
    return entries


def make_dir_entry(short_name: bytes, attr: int, cluster: int, size: int) -> bytes:
    raw = bytearray(32)
    raw[0:11] = short_name
    raw[11] = attr
    struct.pack_into("<H", raw, 20, (cluster >> 16) & 0xFFFF)
    struct.pack_into("<H", raw, 26, cluster & 0xFFFF)
    struct.pack_into("<I", raw, 28, size & 0xFFFFFFFF)
    return bytes(raw)


class Fat32Builder:
    def __init__(self):
        self.image = bytearray(TOTAL_SECTORS * SECTOR_SIZE)
        self.fat = [0] * (total_clusters + 2)
        self.fat[0] = 0x0FFFFFF8
        self.fat[1] = 0x0FFFFFFF
        self.next_cluster = ROOT_CLUSTER + 1
        self.fat[ROOT_CLUSTER] = FAT_EOC

    def cluster_offset(self, cluster: int) -> int:
        lba = RESERVED_SECTORS + NUM_FATS * fat_size + (cluster - 2) * SECTORS_PER_CLUSTER
        return lba * SECTOR_SIZE

    def alloc_chain(self, count: int) -> list[int]:
        if count <= 0:
            return []
        chain = list(range(self.next_cluster, self.next_cluster + count))
        self.next_cluster += count
        if self.next_cluster >= total_clusters + 2:
            raise RuntimeError("Disk image full while seeding goros_data/")
        for i, c in enumerate(chain):
            self.fat[c] = chain[i + 1] if i + 1 < count else FAT_EOC
        return chain

    def write_cluster_data(self, chain: list[int], data: bytes):
        for i, c in enumerate(chain):
            off = self.cluster_offset(c)
            chunk = data[i * CLUSTER_SIZE : (i + 1) * CLUSTER_SIZE]
            self.image[off : off + len(chunk)] = chunk

    def write_directory(self, cluster: int, entries: list[bytes]):
        raw = b"".join(entries)
        needed = max(1, (len(raw) + CLUSTER_SIZE - 1) // CLUSTER_SIZE)
        chain = [cluster]
        if needed > 1:
            extra = self.alloc_chain(needed - 1)
            self.fat[cluster] = extra[0]
            chain.extend(extra)
        self.write_cluster_data(chain, raw)

    def populate_dir(self, host_dir: str, dir_cluster: int, parent_cluster: int):
        entries = []
        used_short = set()

        if parent_cluster != 0:
            entries.append(make_dir_entry(b".          ", 0x10, dir_cluster, 0))
            entries.append(make_dir_entry(b"..         ", 0x10, parent_cluster if parent_cluster != ROOT_CLUSTER else 0, 0))

        try:
            names = sorted(os.listdir(host_dir))
        except OSError:
            names = []

        for name in names:
            full = os.path.join(host_dir, name)
            # Skip hidden/system junk
            if name in (".", ".."):
                continue
            is_dir = os.path.isdir(full)
            short_name = make_short_name(name, used_short, is_dir=is_dir)

            # Use LFN if name isn't already exact uppercase 8.3
            need_lfn = True
            if is_dir:
                c = self.alloc_chain(1)[0]
                if need_lfn:
                    entries.extend(encode_lfn_entries(name, short_name))
                entries.append(make_dir_entry(short_name, 0x10, c, 0))
                self.populate_dir(full, c, dir_cluster)
            else:
                try:
                    with open(full, "rb") as f:
                        data = f.read()
                except OSError:
                    continue
                size = len(data)
                if size > 0:
                    num_c = (size + CLUSTER_SIZE - 1) // CLUSTER_SIZE
                    chain = self.alloc_chain(num_c)
                    self.write_cluster_data(chain, data)
                    first_c = chain[0]
                else:
                    first_c = 0
                if need_lfn:
                    entries.extend(encode_lfn_entries(name, short_name))
                entries.append(make_dir_entry(short_name, 0x20, first_c, size))

        self.write_directory(dir_cluster, entries)

    def finalize(self, out_path: str):
        # Write boot sector (BPB)
        bs = bytearray(SECTOR_SIZE)
        bs[0:3] = b"\xEB\x58\x90"
        bs[3:11] = b"GOROSFAT"
        struct.pack_into("<H", bs, 11, SECTOR_SIZE)       # bytes_per_sector
        bs[13] = SECTORS_PER_CLUSTER                      # sectors_per_cluster
        struct.pack_into("<H", bs, 14, RESERVED_SECTORS)  # reserved_sector_count
        bs[16] = NUM_FATS                                 # table_count
        struct.pack_into("<H", bs, 17, 0)                 # root_entry_count (0 for FAT32)
        struct.pack_into("<H", bs, 19, 0)                 # total_sectors_16
        bs[21] = 0xF8                                     # media_type
        struct.pack_into("<H", bs, 22, 0)                 # table_size_16
        struct.pack_into("<H", bs, 24, 63)                # sectors_per_track
        struct.pack_into("<H", bs, 26, 255)               # head_side_count
        struct.pack_into("<I", bs, 28, 0)                 # hidden_sector_count
        struct.pack_into("<I", bs, 32, TOTAL_SECTORS)     # total_sectors_32
        struct.pack_into("<I", bs, 36, fat_size)          # table_size_32
        struct.pack_into("<H", bs, 40, 0)                 # ext_flags
        struct.pack_into("<H", bs, 42, 0)                 # fs_version
        struct.pack_into("<I", bs, 44, ROOT_CLUSTER)      # root_cluster
        struct.pack_into("<H", bs, 48, 1)                 # fs_info
        struct.pack_into("<H", bs, 50, 6)                 # backup_boot_sector
        bs[64] = 0x80
        bs[66] = 0x29
        struct.pack_into("<I", bs, 67, 0x20261225)
        bs[71:82] = b"GOROS      "
        bs[82:90] = b"FAT32   "
        bs[510] = 0x55
        bs[511] = 0xAA

        self.image[0:512] = bs
        self.image[6 * 512 : 7 * 512] = bs  # backup boot sector

        # FSInfo sector
        fsi = bytearray(SECTOR_SIZE)
        struct.pack_into("<I", fsi, 0, 0x41615252)
        struct.pack_into("<I", fsi, 484, 0x61417272)
        free_clusters = (total_clusters + 2) - self.next_cluster
        struct.pack_into("<I", fsi, 488, free_clusters)
        struct.pack_into("<I", fsi, 492, self.next_cluster)
        struct.pack_into("<I", fsi, 508, 0xAA550000)
        self.image[512:1024] = fsi

        # Write FAT1 and FAT2
        fat_bytes = bytearray(fat_size * SECTOR_SIZE)
        for i, val in enumerate(self.fat):
            if i * 4 + 4 <= len(fat_bytes):
                struct.pack_into("<I", fat_bytes, i * 4, val & 0x0FFFFFFF)
        fat1_off = RESERVED_SECTORS * SECTOR_SIZE
        fat2_off = (RESERVED_SECTORS + fat_size) * SECTOR_SIZE
        self.image[fat1_off : fat1_off + len(fat_bytes)] = fat_bytes
        self.image[fat2_off : fat2_off + len(fat_bytes)] = fat_bytes

        with open(out_path, "wb") as f:
            f.write(self.image)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "goros_data"
    out = sys.argv[2] if len(sys.argv) > 2 else "goros_disk.img"
    b = Fat32Builder()
    b.populate_dir(src, ROOT_CLUSTER, 0)
    b.finalize(out)
    print(f"FAT32 disk imaji olusturuldu: {out} ({TOTAL_MB} MB, kaynak: {src})")


if __name__ == "__main__":
    main()
