"""Create a deterministic 16 MiB FAT16 card containing esxDOS 0.8.9.

Normal builds/tests do not download anything. This explicit preparation command
accepts an existing ZIP, or downloads the pinned upstream release on request.
No mounting, formatting physical drives, or filesystem dependencies are needed.
"""

import argparse
import hashlib
from pathlib import Path, PurePosixPath
import struct
import urllib.request
import zipfile

URL = "https://www.esxdos.org/files/esxdos089.zip"
SHA256 = "d455888361cd13d455e362a4c841452b6f4568d30f9069443044affdd40de9a4"


def make_image(archive, destination):
    raw = Path(archive).read_bytes()
    if hashlib.sha256(raw).hexdigest() != SHA256:
        raise ValueError("Not the pinned esxDOS 0.8.9 release ZIP")
    # 16 MiB disk, FAT16 primary partition starting at LBA 128, 2 sectors/cluster.
    start, total, spc, fatsz, root_entries = 128, 32768 - 128, 2, 64, 512
    fat_start = start + 1
    root_start = fat_start + 2 * fatsz
    data_start = root_start + root_entries // 16
    image = bytearray(32768 * 512)
    image[446:462] = struct.pack(
        "<B3sB3sII", 0x80, b"\xfe\xff\xff", 6, b"\xfe\xff\xff", start, total
    )
    image[510:512] = b"\x55\xaa"
    boot = memoryview(image)[start * 512 : (start + 1) * 512]
    boot[:11] = b"\xeb\x3c\x90SIZIFSIM"
    struct.pack_into(
        "<HBHBHHBHHHII",
        boot,
        11,
        512,
        spc,
        1,
        2,
        root_entries,
        total,
        0xF8,
        fatsz,
        32,
        16,
        start,
        0,
    )
    boot[36:62] = struct.pack(
        "<BBB I 11s 8s", 0x80, 0, 0x29, 0x5120089, b"SIZIF512   ", b"FAT16   "
    )
    boot[510:512] = b"\x55\xaa"
    fat = [0] * (fatsz * 256)
    fat[0:2] = [0xFFF8, 0xFFFF]
    next_cluster = 2
    directories = {"": []}
    contents = {}
    with zipfile.ZipFile(archive) as z:
        for item in z.infolist():
            p = PurePosixPath(item.filename)
            if p.is_absolute() or ".." in p.parts:
                raise ValueError("Unsafe ZIP path")
            if item.is_dir():
                directories[str(p)] = []
            else:
                contents[str(p)] = z.read(item)
                parent = str(p.parent) if str(p.parent) != "." else ""
                directories.setdefault(parent, [])
    contents["SIMTEST.TXT"] = b"Sizif-512 SD read/write test\r\n"

    # Host-visible, standard short-name FAT directory entries.
    def name83(name):
        bits = name.upper().rsplit(".", 1)
        stem, ext = (bits + [""])[:2] if len(bits) == 1 else bits
        if len(stem) > 8 or len(ext) > 3:
            raise ValueError("Not an 8.3 name: " + name)
        return (stem.ljust(8) + ext.ljust(3)).encode("ascii")

    def allocate(data):
        nonlocal next_cluster
        count = max(1, (len(data) + spc * 512 - 1) // (spc * 512))
        first = next_cluster
        if first + count > min(len(fat), (total - (data_start - start)) // spc + 2):
            raise ValueError("Card full")
        for cluster in range(first, first + count):
            fat[cluster] = cluster + 1 if cluster + 1 < first + count else 0xFFFF
        offset = (data_start + (first - 2) * spc) * 512
        image[offset : offset + len(data)] = data
        next_cluster += count
        return first

    def entry(name, attributes, cluster, size):
        return struct.pack("<11sB10sHHHI", name, attributes, b"\0" * 10, 0, 0x5221, cluster, size)

    dir_clusters = {"": 0}
    for directory in sorted(directories, key=lambda d: (d.count("/"), d)):
        if not directory:
            continue
        # All release directories fit in two clusters (64 entries).
        dir_clusters[directory] = allocate(bytes(spc * 512 * 2))
    for filename, data in sorted(contents.items()):
        p = PurePosixPath(filename)
        parent = str(p.parent) if str(p.parent) != "." else ""
        directories[parent].append(entry(name83(p.name), 0x20, allocate(data), len(data)))
    for directory in sorted(directories):
        if directory:
            p = PurePosixPath(directory)
            parent = str(p.parent) if str(p.parent) != "." else ""
            directories[parent].append(entry(name83(p.name), 0x10, dir_clusters[directory], 0))
    for directory, entries in directories.items():
        if not directory:
            offset = root_start * 512
            limit = root_entries * 32
        else:
            p = PurePosixPath(directory)
            parent = str(p.parent) if str(p.parent) != "." else ""
            entries = [
                entry(b".          ", 0x10, dir_clusters[directory], 0),
                entry(b"..         ", 0x10, dir_clusters[parent], 0),
            ] + entries
            offset = (data_start + (dir_clusters[directory] - 2) * spc) * 512
            limit = spc * 512 * 2
        data = b"".join(entries)
        if len(data) >= limit:
            raise ValueError("Directory full")
        image[offset : offset + len(data)] = data
    packed = struct.pack("<" + "H" * len(fat), *fat)
    for sector in (fat_start, fat_start + fatsz):
        image[sector * 512 : (sector + fatsz) * 512] = packed
    dest = Path(destination)
    dest.parent.mkdir(parents=True, exist_ok=True)
    with dest.open("xb") as f:
        f.write(image)
    print(f"Created {dest}: FAT16, {len(contents)} files, esxDOS 0.8.9")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--zip", type=Path, default=Path("out/esxdos089.zip"))
    p.add_argument(
        "--download", action="store_true", help="explicitly download the pinned release if absent"
    )
    p.add_argument("--output", type=Path, default=Path("out/esxdos089.img"))
    a = p.parse_args()
    if a.output.exists():
        p.error("Output exists; choose a new path (existing cards are never overwritten)")
    if not a.zip.exists() and a.download:
        a.zip.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(URL, timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != SHA256:
            raise ValueError("Release checksum mismatch")
        a.zip.write_bytes(data)
    make_image(a.zip, a.output)
