#!/usr/bin/env python3
"""Extract the most wanted game (2005) installer ISO into game/.

Pure stdlib. Stage 1 mirrors the disc (ISO9660, Joliet names preferred)
into game/_iso/. Stage 2 unpacks the numbered ZIP64 payload archives
(<n>compressed.zip) directly from the ISO into game/ and copies the loose
runtime files from the disc root next to them, giving an "installed"
layout. The ZIP parts are not copied into _iso/ unless --keep-zips.
"""
import argparse
import shutil
import struct
import sys
import zipfile
from pathlib import Path

SECTOR = 2048
REPO = Path(__file__).resolve().parent.parent
DEFAULT_ISO = Path(
    "/mnt/dump/Downloads/<game>"
    "<installer>.iso"
)
# Loose disc-root files that belong to an installed tree (see
# common_filelist.txt on the disc). Support/ etc. stay in _iso/ only.
ASSEMBLE_FILES = ("speed.exe", "server.dll", "server.cfg")


class IsoError(Exception):
    pass


def both_endian_u32(buf):
    return struct.unpack("<I", buf[:4])[0]


def parse_record(data, off):
    """One ISO9660 directory record -> (name_bytes, extent, size, is_dir)."""
    length = data[off]
    name_len = data[off + 32]
    name = bytes(data[off + 33 : off + 33 + name_len])
    return (
        name,
        both_endian_u32(data[off + 2 : off + 6]),
        both_endian_u32(data[off + 10 : off + 14]),
        bool(data[off + 25] & 0x02),
        length,
    )


def decode_name(raw, joliet):
    if raw in (b"\x00", b"\x01"):  # "." / ".."
        return None
    if joliet:
        name = raw.decode("utf-16-be", errors="replace")
    else:
        name = raw.decode("cp437", errors="replace")
    name = name.split(";")[0]  # strip ";1" version suffix
    if name.endswith("."):  # ISO9660 "FILE." for empty extension
        name = name[:-1]
    return name


class Iso9660:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.joliet = False
        self.root_rec = self._find_root()

    def _find_root(self):
        pvd = svd = None
        for sector in range(16, 64):
            self.f.seek(sector * SECTOR)
            d = self.f.read(SECTOR)
            if d[1:6] != b"CD001":
                break
            if d[0] == 1:
                pvd = d[156:190]
            elif d[0] == 2 and d[88:91] == b"%/@":  # Joliet escape sequence
                svd = d[156:190]
            elif d[0] == 255:
                break
        if svd is not None:
            self.joliet = True
            return svd
        if pvd is not None:
            return pvd
        raise IsoError("no primary/supplementary volume descriptor found")

    def walk(self, extent=None, size=None, prefix=""):
        """Yield (relpath, extent, size, is_dir) for every entry."""
        if extent is None:
            extent = both_endian_u32(self.root_rec[2:6])
            size = both_endian_u32(self.root_rec[10:14])
        self.f.seek(extent * SECTOR)
        data = self.f.read(size)
        off = 0
        seen_extents = set()
        while off < len(data):
            length = data[off]
            if length == 0:  # padding to next sector boundary
                off = (off // SECTOR + 1) * SECTOR
                continue
            raw, ext, sz, is_dir, _ = parse_record(data, off)
            name = decode_name(raw, self.joliet)
            off += length
            if name is None:
                continue
            rel = f"{prefix}{name}"
            yield rel, ext, sz, is_dir
            if is_dir and ext not in seen_extents:
                seen_extents.add(extent)
                yield from self.walk(ext, sz, rel + "/")

    def read_file(self, extent, size, out):
        self.f.seek(extent * SECTOR)
        remaining = size
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(out, "wb") as o:
            while remaining > 0:
                chunk = self.f.read(min(1 << 20, remaining))
                if not chunk:
                    raise IsoError(f"short read at extent {extent}")
                o.write(chunk)
                remaining -= len(chunk)


class OffsetReader:
    """Seekable view of [start_sector, start_sector*2048 + length) in a file.

    Lets zipfile read a ZIP archive embedded at an offset inside the ISO
    without copying the (multi-GB) parts out first.
    """

    def __init__(self, f, start_sector, length):
        self.f = f
        self.base = start_sector * SECTOR
        self.length = length
        self.pos = 0

    def seek(self, offset, whence=0):
        if whence == 0:
            self.pos = offset
        elif whence == 1:
            self.pos += offset
        elif whence == 2:
            self.pos = self.length + offset
        else:
            raise ValueError(whence)
        return self.pos

    def tell(self):
        return self.pos

    def read(self, n=-1):
        if n is None or n < 0:
            n = self.length - self.pos
        n = min(n, self.length - self.pos)
        if n <= 0:
            return b""
        self.f.seek(self.base + self.pos)
        data = self.f.read(n)
        self.pos += len(data)
        return data

    def readable(self):
        return True

    def seekable(self):
        return True


def safe_join(base, entry_name):
    """Zip entry ('SOUND\\X\\y.big') -> Path under base, traversal rejected."""
    parts = []
    for part in entry_name.replace("\\", "/").split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            raise IsoError(f"unsafe zip entry path: {entry_name!r}")
        parts.append(part)
    return base.joinpath(*parts)


def is_zip_part(name):
    return name.lower().endswith("compressed.zip")


def extract_iso_tree(iso, dest, keep_zips, dry_run):
    count = total = 0
    for rel, ext, sz, is_dir in iso.walk():
        if is_dir:
            if not dry_run:
                (dest / rel).mkdir(parents=True, exist_ok=True)
            continue
        if is_zip_part(rel) and not keep_zips and "/" not in rel:
            print(f"  skip (unpacked in stage 2): {rel}")
            continue
        print(f"  {rel} ({sz} bytes)")
        if not dry_run:
            iso.read_file(ext, sz, dest / rel)
        count += 1
        total += sz
    return count, total


def extract_zip_parts(iso, dest, dry_run):
    root_files = {
        rel: (ext, sz)
        for rel, ext, sz, is_dir in iso.walk()
        if not is_dir and "/" not in rel
    }
    parts = sorted(n for n in root_files if is_zip_part(n))
    if not parts:
        raise IsoError("no <n>compressed.zip parts found on disc")
    total_files = total_bytes = 0
    for part in parts:
        ext, sz = root_files[part]
        print(f"stage 2: {part} ({sz} bytes)")
        zf = zipfile.ZipFile(OffsetReader(iso.f, ext, sz))
        infos = zf.infolist()
        expected = sum(i.file_size for i in infos)
        written = 0
        for i, info in enumerate(infos):
            target = safe_join(dest, info.filename)
            if info.filename.endswith(("/", "\\")):
                if not dry_run:
                    target.mkdir(parents=True, exist_ok=True)
                continue
            if not dry_run:
                target.parent.mkdir(parents=True, exist_ok=True)
                with zf.open(info, "r") as src, open(target, "wb") as o:
                    shutil.copyfileobj(src, o, 1 << 20)
            written += info.file_size
            if (i + 1) % 200 == 0:
                print(f"  {i + 1}/{len(infos)} entries, {written} bytes")
        print(f"  {part}: {len(infos)} entries, {written} bytes "
              f"(expected {expected})")
        if written != expected:
            raise IsoError(f"{part}: size mismatch {written} != {expected}")
        total_files += len(infos)
        total_bytes += written
    return total_files, total_bytes


def assemble_runtime_files(iso, dest, dry_run):
    root_files = {
        rel: (ext, sz)
        for rel, ext, sz, is_dir in iso.walk()
        if not is_dir and "/" not in rel
    }
    for name in ASSEMBLE_FILES:
        if name not in root_files:
            print(f"  warning: {name} not on disc root, skipped")
            continue
        ext, sz = root_files[name]
        print(f"  assemble: {name}")
        if not dry_run:
            iso.read_file(ext, sz, dest / name)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--iso", type=Path, default=DEFAULT_ISO)
    ap.add_argument("--out", type=Path, default=REPO / "game")
    ap.add_argument("--dry-run", action="store_true",
                    help="list what would be extracted, write nothing")
    ap.add_argument("--iso-only", action="store_true",
                    help="only mirror the disc into game/_iso/")
    ap.add_argument("--zip-only", action="store_true",
                    help="only unpack the payload zips (skip disc mirror)")
    ap.add_argument("--keep-zips", action="store_true",
                    help="also copy the compressed.zip parts into _iso/")
    args = ap.parse_args(argv)

    if not args.iso.is_file():
        print(f"error: ISO not found: {args.iso}", file=sys.stderr)
        return 1
    iso = Iso9660(args.iso)
    print(f"iso: {args.iso} ({'Joliet' if iso.joliet else 'ISO9660'} names)")

    if not args.zip_only:
        print("stage 1: disc mirror -> game/_iso/")
        n, sz = extract_iso_tree(iso, args.out / "_iso",
                                 args.keep_zips, args.dry_run)
        print(f"  {n} files, {sz} bytes")
    if not args.iso_only:
        n, sz = extract_zip_parts(iso, args.out, args.dry_run)
        print(f"stage 2 total: {n} entries, {sz} bytes")
        print("stage 3: loose runtime files")
        assemble_runtime_files(iso, args.out, args.dry_run)
    print("done." + (" (dry run)" if args.dry_run else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
