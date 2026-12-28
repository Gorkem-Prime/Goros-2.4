#!/usr/bin/env python3
"""
GOROS 2.4 - GRUB'suz ISO 9660 + El-Torito (No-Emulation) Imaj Olusturucu
Gereksinim: Sadece Python 3 (xorriso, mkisofs, grub-mkrescue, mtools GEREKMEZ).

Kullanim:
    python scripts/make_iso.py build/goros.elf build/el_torito_boot.bin build/goros2.4.iso
"""

import struct
import sys
from pathlib import Path

SECTOR = 2048
LOAD_BASE = 0x00100000


def extract_elf64_flat(elf_bytes: bytes):
    """ELF64 PT_LOAD segmentlerinden 0x00100000 tabanli duz bellek imajini cikarir."""
    if elf_bytes[:4] != b"\x7fELF" or elf_bytes[4] != 2:
        raise ValueError("Gecerli bir ELF64 dosyasi degil.")

    e_entry = struct.unpack_from("<Q", elf_bytes, 24)[0]
    e_phoff = struct.unpack_from("<Q", elf_bytes, 32)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", elf_bytes, 54)

    segs = []
    min_addr = None
    max_end = 0
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, _p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, _p_align = (
            struct.unpack_from("<IIQQQQQQ", elf_bytes, off)
        )
        if p_type != 1 or p_filesz == 0:
            continue
        addr = p_paddr if p_paddr != 0 else p_vaddr
        if min_addr is None or addr < min_addr:
            min_addr = addr
        if addr + p_filesz > max_end:
            max_end = addr + p_filesz
        segs.append((addr, p_offset, p_filesz))

    if not segs or min_addr is None:
        raise ValueError("ELF icinde yuklenebilir PT_LOAD segmenti bulunamadi.")

    base = min_addr if min_addr < LOAD_BASE else LOAD_BASE
    size = max_end - base
    flat = bytearray(size)
    for addr, p_offset, p_filesz in segs:
        dst = addr - base
        flat[dst : dst + p_filesz] = elf_bytes[p_offset : p_offset + p_filesz]

    return bytes(flat), base, e_entry


def pad_sector(data: bytes) -> bytes:
    rem = len(data) % SECTOR
    return data if rem == 0 else data + b"\x00" * (SECTOR - rem)


def both16(v: int) -> bytes:
    return struct.pack("<H", v) + struct.pack(">H", v)


def both32(v: int) -> bytes:
    return struct.pack("<I", v) + struct.pack(">I", v)


def build_dir_record(name_bytes: bytes, lba: int, size: int, is_dir: bool) -> bytes:
    name_len = len(name_bytes)
    rec_len = 33 + name_len
    if rec_len % 2 == 1:
        rec_len += 1
    rec = bytearray(rec_len)
    rec[0] = rec_len
    rec[2:10] = both32(lba)
    rec[10:18] = both32(size)
    rec[25] = 0x02 if is_dir else 0x00
    rec[28:32] = both16(1)
    rec[32] = name_len
    rec[33 : 33 + name_len] = name_bytes
    return bytes(rec)


def build_root_dir(root_lba: int) -> bytes:
    """Valid ISO 9660 root directory containing '.' and '..' (required by VMware BIOS)."""
    sec = bytearray(SECTOR)
    dot = build_dir_record(b"\x00", root_lba, SECTOR, True)
    dotdot = build_dir_record(b"\x01", root_lba, SECTOR, True)
    sec[0 : len(dot)] = dot
    sec[len(dot) : len(dot) + len(dotdot)] = dotdot
    return bytes(sec)


def build_pvd(total_sectors: int, root_lba: int, vol_id: str = "GOROS_2_4") -> bytes:
    pvd = bytearray(SECTOR)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[8:40] = b"GOROS".ljust(32, b" ")
    pvd[40:72] = vol_id.encode("ascii").ljust(32, b" ")
    pvd[80:88] = both32(total_sectors)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(SECTOR)
    root = build_dir_record(b"\x00", root_lba, SECTOR, True)
    pvd[156 : 156 + len(root)] = root
    pvd[881] = 1
    return bytes(pvd)


def build_boot_record(catalog_lba: int) -> bytes:
    br = bytearray(SECTOR)
    br[0] = 0
    br[1:6] = b"CD001"
    br[6] = 1
    br[7:39] = b"EL TORITO SPECIFICATION".ljust(32, b"\x00")
    struct.pack_into("<I", br, 71, catalog_lba)
    return bytes(br)


def build_terminator() -> bytes:
    t = bytearray(SECTOR)
    t[0] = 255
    t[1:6] = b"CD001"
    t[6] = 1
    return bytes(t)


def build_boot_catalog(boot_lba: int, load_sectors_512: int = 4) -> bytes:
    cat = bytearray(SECTOR)
    # Validation Entry (32 bayt)
    val = bytearray(32)
    val[0] = 0x01  # Header ID
    val[1] = 0x00  # Platform: 80x86
    val[4:28] = b"GOROS".ljust(24, b"\x00")
    val[30] = 0x55
    val[31] = 0xAA
    words = struct.unpack("<16H", val)
    checksum = (-sum(words)) & 0xFFFF
    struct.pack_into("<H", val, 28, checksum)
    cat[0:32] = val

    # Initial/Default Entry (32 bayt)
    ent = bytearray(32)
    ent[0] = 0x88  # Bootable
    ent[1] = 0x00  # No emulation
    struct.pack_into("<H", ent, 2, 0x07C0)  # Load segment -> 0x7C00
    ent[4] = 0x00
    struct.pack_into("<H", ent, 6, load_sectors_512)
    struct.pack_into("<I", ent, 8, boot_lba)
    cat[32:64] = ent
    return bytes(cat)


def main():
    if len(sys.argv) != 4:
        print("Kullanim: python scripts/make_iso.py <goros.elf> <el_torito_boot.bin> <goros2.4.iso>")
        sys.exit(1)

    elf_path, boot_path, iso_path = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
    elf_bytes = elf_path.read_bytes()
    boot_bin = bytearray(boot_path.read_bytes())

    flat_kernel, load_base, entry_addr = extract_elf64_flat(elf_bytes)
    kernel_padded = pad_sector(flat_kernel)
    kernel_sectors = len(kernel_padded) // SECTOR

    magic_pos = boot_bin.find(b"GORO")
    if magic_pos < 0:
        raise ValueError("Bootloader icinde 'GORO' patch imzasi bulunamadi.")

    root_lba = 19
    catalog_lba = 20
    boot_lba = 21
    kernel_lba = 22
    struct.pack_into("<IIII", boot_bin, magic_pos + 4, kernel_lba, kernel_sectors, load_base, entry_addr)
    boot_padded = pad_sector(bytes(boot_bin))

    total_sectors = kernel_lba + kernel_sectors

    iso = bytearray()
    iso += b"\x00" * (16 * SECTOR)                  # LBA 0..15: System area
    iso += build_pvd(total_sectors, root_lba)       # LBA 16: PVD
    iso += build_boot_record(catalog_lba)           # LBA 17: El-Torito BRVD
    iso += build_terminator()                       # LBA 18: VDST
    iso += build_root_dir(root_lba)                 # LBA 19: Root Directory ('.' & '..')
    iso += build_boot_catalog(boot_lba, 4)          # LBA 20: Boot Catalog
    iso += boot_padded                              # LBA 21: Bootloader
    iso += kernel_padded                            # LBA 22+: Kernel

    iso_path.parent.mkdir(parents=True, exist_ok=True)
    iso_path.write_bytes(iso)
    print(f"[OK] GRUB'suz ISO olusturuldu (VMware/VBox/QEMU uyumlu): {iso_path}")
    print(f"     Boyut: {len(iso)} bayt ({total_sectors} sektor)")
    print(f"     Kernel yukleme adresi: 0x{load_base:08X}, giris (_start): 0x{entry_addr:08X}")
    print(f"     Kernel sektor sayisi: {kernel_sectors} (LBA {kernel_lba})")


if __name__ == "__main__":
    main()
