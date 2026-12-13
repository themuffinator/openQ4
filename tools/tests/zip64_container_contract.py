#!/usr/bin/env python3
"""Contract and compiled behavioral tests for 64-bit / ZIP64 PK4 container support."""
from __future__ import annotations

import argparse
import ctypes
import os
import re
import shutil
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(relative_path: str) -> str:
    path = ROOT / relative_path
    if not path.is_file():
        raise AssertionError(f"Required file not found: {path}")
    # Sources may carry 8-bit cp1252 bytes; latin-1 decodes any byte.
    data = path.read_bytes()
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        text = data.decode("latin-1")
    return text.replace("\r\n", "\n")


def require(text: str, token: str, context: str) -> None:
    if token not in text:
        raise AssertionError(f"Missing {token!r} in {context}")


def reject(text: str, token: str, context: str) -> None:
    if token in text:
        raise AssertionError(f"Unexpected {token!r} in {context}")


def check_source_contracts() -> None:
    unzip_h = read("src/framework/Unzip.h")
    unzip_cpp = read("src/framework/Unzip.cpp")
    file_h = read("src/framework/File.h")
    file_cpp = read("src/framework/File.cpp")
    fs_cpp = read("src/framework/FileSystem.cpp")

    for token in (
        "uint64_t number_entry;",
        "uint64_t compressed_size;",
        "uint64_t uncompressed_size;",
        "uint64_t offset_curfile;",
        "uint64_t pos_in_zipfile;",
        "uint64_t pos_in_central_dir;",
        "uint64_t size_central_dir;",
        "uint64_t offset_central_dir;",
        "extern int unzGetCurrentFileInfoPosition (unzFile file, uint64_t *pos );",
        "extern int unzSetCurrentFileInfoPosition (unzFile file, uint64_t pos );",
        "extern int64_t unztell64 (unzFile file);",
    ):
        require(unzip_h, token, "src/framework/Unzip.h")

    for token in (
        "ZIP_SIG_ZIP64_EOCD",
        "ZIP_SIG_ZIP64_LOCATOR",
        "ZIP_EXTRA_ZIP64_ID",
        "_fseeki64(",
        "_ftelli64(",
        "fseeko(",
        "ftello(",
        "static_assert( std::is_trivially_copyable<unz_s>::value",
        "us.gi.number_entry > us.size_central_dir / SIZECENTRALDIRITEM",
        "unzlocal_ReadZip64EOCD(",
        "unzlocal_ParseZip64CentralExtra(",
        "unzlocal_ParseZip64LocalExtra(",
    ):
        require(unzip_cpp, token, "src/framework/Unzip.cpp")

    # No 32-bit stdio fseek/ftell anywhere in Unzip.cpp
    if re.search(r"\bfseek\s*\(|\bftell\s*\(", unzip_cpp):
        raise AssertionError("Unzip.cpp must use 64-bit stdio (_fseeki64/fseeko), not 32-bit fseek/ftell")

    require(file_h, "uint64_t\t\t\t\tzipFilePos;", "src/framework/File.h")
    require(file_cpp, "unzSetCurrentFileInfoPosition( z, zipFilePos )", "src/framework/File.cpp")
    require(file_cpp, "unztell64( z )", "src/framework/File.cpp")

    require(fs_cpp, "uint64_t\t\t\tpos;", "src/framework/FileSystem.cpp fileInPack_t")
    require(fs_cpp, "uint64_t\t\t\tlength;", "src/framework/FileSystem.cpp pack_t")
    require(fs_cpp, "static bool FS_DirectFileLength64(", "src/framework/FileSystem.cpp")
    require(fs_cpp, "static_cast<unsigned long long>( search->pack->length )", "src/framework/FileSystem.cpp content key")
    require(
        fs_cpp,
        "gi.number_entry > static_cast<uint64_t>( idMath::INT_MAX / 4 )",
        "src/framework/FileSystem.cpp entry count MD4 bound",
    )
    require(
        fs_cpp,
        "pak->length > static_cast<uint64_t>( idMath::INT_MAX )",
        "src/framework/FileSystem.cpp ValidateDownloadPak 2 GiB cap",
    )

    load_zip = fs_cpp.split("pack_t *idFileSystemLocal::LoadZipFile(", 1)[1].split(
        "int idFileSystemLocal::AddZipFile(", 1
    )[0]
    if re.search(r"\bfseek\s*\(|\bftell\s*\(", load_zip):
        raise AssertionError("LoadZipFile must use FS_DirectFileLength64, not 32-bit fseek/ftell")
    reject(load_zip, 'PK4 \'%s\' is too large for the legacy file interface', "LoadZipFile must allow >2 GiB PK4s")


def make_sparse(file_obj) -> bool:
    if os.name != "nt":
        return True
    import msvcrt

    handle = msvcrt.get_osfhandle(file_obj.fileno())
    bytes_returned = ctypes.c_ulong(0)
    FSCTL_SET_SPARSE = 0x000900C4
    ok = ctypes.windll.kernel32.DeviceIoControl(
        ctypes.c_void_p(handle),
        FSCTL_SET_SPARSE,
        None,
        0,
        None,
        0,
        ctypes.byref(bytes_returned),
        None,
    )
    return bool(ok)


def encode_raw_deflate_stored(data: bytes) -> bytes:
    """Valid RFC 1951 raw deflate stream built from uncompressed (BTYPE=00) blocks.

    Both zlib-ng and the standalone test shim decode this stream identically.
    """
    out = bytearray()
    pos = 0
    total = len(data)
    while True:
        chunk = data[pos : pos + 65535]
        pos += len(chunk)
        bfinal = 1 if pos >= total else 0
        nlen = len(chunk)
        out.append(bfinal)  # BFINAL | (BTYPE=00 << 1)
        out.extend(struct.pack("<HH", nlen, (~nlen) & 0xFFFF))
        out.extend(chunk)
        if bfinal:
            break
    return bytes(out)


def zip64_extra(uncomp: int | None = None, comp: int | None = None, offset: int | None = None, disk: int | None = None) -> bytes:
    payload = bytearray()
    if uncomp is not None:
        payload.extend(struct.pack("<Q", uncomp))
    if comp is not None:
        payload.extend(struct.pack("<Q", comp))
    if offset is not None:
        payload.extend(struct.pack("<Q", offset))
    if disk is not None:
        payload.extend(struct.pack("<I", disk))
    return struct.pack("<HH", 0x0001, len(payload)) + bytes(payload)


def build_local_header(
    name: bytes,
    method: int,
    flags: int,
    crc: int,
    comp_size: int,
    uncomp_size: int,
    extra: bytes = b"",
    force_zip64_sizes: bool = False,
) -> bytes:
    use_z64 = force_zip64_sizes or comp_size >= 0xFFFFFFFF or uncomp_size >= 0xFFFFFFFF
    if flags & 8:
        hdr_crc, hdr_comp, hdr_uncomp = 0, 0, 0
        hdr_extra = extra
    elif use_z64:
        hdr_crc, hdr_comp, hdr_uncomp = crc, 0xFFFFFFFF, 0xFFFFFFFF
        hdr_extra = extra + zip64_extra(uncomp=uncomp_size, comp=comp_size)
    else:
        hdr_crc, hdr_comp, hdr_uncomp = crc, comp_size, uncomp_size
        hdr_extra = extra
    return (
        struct.pack(
            "<IHHHHHIIIHH",
            0x04034B50,
            45 if use_z64 else 20,
            flags,
            method,
            0,
            0,
            hdr_crc,
            hdr_comp,
            hdr_uncomp,
            len(name),
            len(hdr_extra),
        )
        + name
        + hdr_extra
    )


def build_central_header(
    name: bytes,
    method: int,
    flags: int,
    crc: int,
    comp_size: int,
    uncomp_size: int,
    local_offset: int,
    extra: bytes = b"",
    comment: bytes = b"",
    disk_start: int = 0,
    force_zip64: bool = False,
) -> bytes:
    need_uncomp = force_zip64 or uncomp_size >= 0xFFFFFFFF
    need_comp = force_zip64 or comp_size >= 0xFFFFFFFF
    need_off = force_zip64 or local_offset >= 0xFFFFFFFF
    need_disk = disk_start >= 0xFFFF
    z64 = b""
    if need_uncomp or need_comp or need_off or need_disk:
        z64 = zip64_extra(
            uncomp=uncomp_size if need_uncomp else None,
            comp=comp_size if need_comp else None,
            offset=local_offset if need_off else None,
            disk=disk_start if need_disk else None,
        )
    full_extra = extra + z64
    return (
        struct.pack(
            "<IHHHHHHIIIHHHHHII",
            0x02014B50,
            45 if z64 else 20,
            45 if z64 else 20,
            flags,
            method,
            0,
            0,
            crc,
            0xFFFFFFFF if need_comp else comp_size,
            0xFFFFFFFF if need_uncomp else uncomp_size,
            len(name),
            len(full_extra),
            len(comment),
            0xFFFF if need_disk else disk_start,
            0,
            0,
            0xFFFFFFFF if need_off else local_offset,
        )
        + name
        + full_extra
        + comment
    )


def build_eocd(
    num_entries: int,
    cd_size: int,
    cd_offset: int,
    comment: bytes = b"",
    force_zip64: bool = False,
    disk_num: int = 0,
    disk_cd: int = 0,
    total_disks: int = 1,
) -> bytes:
    need_z64 = (
        force_zip64
        or num_entries >= 0xFFFF
        or cd_size >= 0xFFFFFFFF
        or cd_offset >= 0xFFFFFFFF
    )
    out = bytearray()
    if need_z64:
        z64_eocd_offset = cd_offset + cd_size
        # ZIP64 EOCD (56 bytes)
        out.extend(
            struct.pack(
                "<IQHHIIQQQQ",
                0x06064B50,
                44,
                45,
                45,
                disk_num,
                disk_cd,
                num_entries,
                num_entries,
                cd_size,
                cd_offset,
            )
        )
        # ZIP64 EOCD Locator (20 bytes)
        out.extend(struct.pack("<IIQI", 0x07064B50, disk_cd, z64_eocd_offset, total_disks))
    out.extend(
        struct.pack(
            "<IHHHHIIH",
            0x06054B50,
            0xFFFF if disk_num >= 0xFFFF else disk_num,
            0xFFFF if disk_cd >= 0xFFFF else disk_cd,
            0xFFFF if num_entries >= 0xFFFF else num_entries,
            0xFFFF if num_entries >= 0xFFFF else num_entries,
            0xFFFFFFFF if cd_size >= 0xFFFFFFFF else cd_size,
            0xFFFFFFFF if cd_offset >= 0xFFFFFFFF else cd_offset,
            len(comment),
        )
    )
    out.extend(comment)
    return bytes(out)


def create_fixtures(work_dir: Path) -> dict[str, Path]:
    fixtures: dict[str, Path] = {}

    # 1. Classic ZIP32 with stored, deflated, local extra, comment, and data descriptor
    p1 = work_dir / "classic.pk4"
    entries = []
    buf = bytearray()
    payload_a = b"Hello classic stored PK4 payload!" * 128
    payload_b = b"Deflated RFC1951 BTYPE00 payload with repeated text 0123456789abcdef\n" * 64
    payload_c = b"Data-descriptor (bit 3) member payload"

    for name, data, method, flags, extra in (
        (b"alpha/stored.txt", payload_a, 0, 0, b"LOCX\x04\x00ABCD"),
        (b"beta/deflated.txt", payload_b, 8, 0, b""),
        (b"gamma/dd.txt", payload_c, 8, 8, b""),
        (b"delta/empty.txt", b"", 0, 0, b""),
    ):
        crc = zlib.crc32(data) & 0xFFFFFFFF
        comp = data if method == 0 else encode_raw_deflate_stored(data)
        off = len(buf)
        buf.extend(build_local_header(name, method, flags, crc, len(comp), len(data), extra=extra))
        buf.extend(comp)
        if flags & 8:
            buf.extend(struct.pack("<IIII", 0x08074B50, crc, len(comp), len(data)))
        entries.append(build_central_header(name, method, flags, crc, len(comp), len(data), off))
    cd_off = len(buf)
    cd = b"".join(entries)
    buf.extend(cd)
    buf.extend(build_eocd(len(entries), len(cd), cd_off, comment=b"classic-global-comment"))
    p1.write_bytes(buf)
    fixtures["classic"] = p1

    # 2. Empty ZIP32 archive (EOCD at offset 0)
    p2 = work_dir / "empty.pk4"
    p2.write_bytes(build_eocd(0, 0, 0))
    fixtures["empty"] = p2

    # 3. Max-length 65,535-byte global comment with fake PK\x05\x06 signature inside comment
    p3 = work_dir / "max_comment.pk4"
    fake_sig = b"PK\x05\x06" + bytes(18)
    max_comment = (b"C" * (65535 - len(fake_sig) - 10)) + fake_sig + b"TAIL012345"
    assert len(max_comment) == 65535
    d3 = b"max-comment-member"
    crc3 = zlib.crc32(d3) & 0xFFFFFFFF
    lh3 = build_local_header(b"maxc.txt", 0, 0, crc3, len(d3), len(d3)) + d3
    cd3 = build_central_header(b"maxc.txt", 0, 0, crc3, len(d3), len(d3), 0)
    p3.write_bytes(lh3 + cd3 + build_eocd(1, len(cd3), len(lh3), comment=max_comment))
    fixtures["max_comment"] = p3

    # 4. >65,535-entry ZIP64 archive (70,000 entries)
    p4 = work_dir / "many_entries_zip64.pk4"
    num_many = 70000
    with p4.open("wb") as f:
        cd_chunks = []
        # First 69,999 entries share tiny empty local headers; last entry has real deflated payload
        empty_lh = build_local_header(b"e/00000", 0, 0, 0, 0, 0)
        # Write unique names so central directory is well-formed
        pos = 0
        for idx in range(num_many - 1):
            name = f"e/{idx:05d}".encode("ascii")
            lh = build_local_header(name, 0, 0, 0, 0, 0)
            f.write(lh)
            cd_chunks.append(build_central_header(name, 0, 0, 0, 0, 0, pos))
            pos += len(lh)
        last_name = b"e/69999.txt"
        last_data = b"entry-69999-zip64-verified"
        last_crc = zlib.crc32(last_data) & 0xFFFFFFFF
        last_comp = encode_raw_deflate_stored(last_data)
        last_lh = build_local_header(last_name, 8, 0, last_crc, len(last_comp), len(last_data))
        f.write(last_lh)
        f.write(last_comp)
        cd_chunks.append(build_central_header(last_name, 8, 0, last_crc, len(last_comp), len(last_data), pos))
        pos += len(last_lh) + len(last_comp)
        cd_bytes = b"".join(cd_chunks)
        f.write(cd_bytes)
        f.write(build_eocd(num_many, len(cd_bytes), pos, force_zip64=True))
    fixtures["many_entries"] = p4

    # 5. SFX ZIP64 archive (prepended prefix + local extra + deflated member)
    p5 = work_dir / "sfx_zip64.pk4"
    sfx_prefix = b"SFX_STUB_PREFIX_" * 8  # 128 bytes
    sfx_data = b"Payload inside SFX ZIP64 archive"
    sfx_crc = zlib.crc32(sfx_data) & 0xFFFFFFFF
    sfx_comp = encode_raw_deflate_stored(sfx_data)
    sfx_lh = build_local_header(b"sfx/file.txt", 8, 0, sfx_crc, len(sfx_comp), len(sfx_data), extra=b"SX\x04\x001234", force_zip64_sizes=True)
    sfx_cd = build_central_header(b"sfx/file.txt", 8, 0, sfx_crc, len(sfx_comp), len(sfx_data), 0, force_zip64=True)
    sfx_eocd = build_eocd(1, len(sfx_cd), len(sfx_lh) + len(sfx_comp), force_zip64=True)
    p5.write_bytes(sfx_prefix + sfx_lh + sfx_comp + sfx_cd + sfx_eocd)
    fixtures["sfx_zip64"] = p5

    # 6. >2.5 GiB and >4.2 GiB sparse ZIP64 archive (both below-4GiB and above-4GiB members, CD > 4 GiB)
    p6 = work_dir / "over4gb_zip64.pk4"
    with p6.open("wb") as f:
        sparse_ok = make_sparse(f)
        if not sparse_ok:
            raise RuntimeError("Sparse files are required for the >4 GiB ZIP64 test")
        # Member 0 at offset 0 (below 2 GiB)
        m0_data = b"member-at-0-bytes"
        m0_crc = zlib.crc32(m0_data) & 0xFFFFFFFF
        m0_lh = build_local_header(b"low/zero.txt", 0, 0, m0_crc, len(m0_data), len(m0_data))
        f.write(m0_lh)
        f.write(m0_data)

        # Member 1 at offset 2.5 GiB (0xA0000000 — breaks 32-bit signed long fseek/ftell)
        off1 = 0xA0000000
        f.seek(off1)
        m1_data = b"member-past-2gb-stored-boundary-" * 32
        m1_crc = zlib.crc32(m1_data) & 0xFFFFFFFF
        m1_lh = build_local_header(b"mid/past2gb.bin", 0, 0, m1_crc, len(m1_data), len(m1_data))
        f.write(m1_lh)
        f.write(m1_data)

        # Member 2 at offset 4.125 GiB (0x108000000 — requires ZIP64 64-bit local offset + local extra)
        off2 = 0x108000000
        f.seek(off2)
        m2_data = b"member-past-4gb-zip64-deflated-bc7-texture-pack!" * 64
        m2_crc = zlib.crc32(m2_data) & 0xFFFFFFFF
        m2_comp = encode_raw_deflate_stored(m2_data)
        m2_lh = build_local_header(
            b"dds/textures/highres/wall_bc7.dds",
            8,
            0,
            m2_crc,
            len(m2_comp),
            len(m2_data),
            extra=b"Z6\x04\x00HI64",
            force_zip64_sizes=True,
        )
        f.write(m2_lh)
        f.write(m2_comp)

        # Member 3 right after Member 2, past 4.125 GiB, with Data Descriptor (bit 3)
        off3 = f.tell()
        m3_data = b"member-past-4gb-zip64-data-descriptor"
        m3_crc = zlib.crc32(m3_data) & 0xFFFFFFFF
        m3_comp = encode_raw_deflate_stored(m3_data)
        m3_lh = build_local_header(b"dds/textures/highres/dd_past4gb.dds", 8, 8, m3_crc, len(m3_comp), len(m3_data))
        f.write(m3_lh)
        f.write(m3_comp)
        f.write(struct.pack("<IIQQ", 0x08074B50, m3_crc, len(m3_comp), len(m3_data)))

        cd_off6 = f.tell()
        assert cd_off6 > 0xFFFFFFFF
        cd6 = b"".join(
            [
                build_central_header(b"low/zero.txt", 0, 0, m0_crc, len(m0_data), len(m0_data), 0),
                build_central_header(b"mid/past2gb.bin", 0, 0, m1_crc, len(m1_data), len(m1_data), off1),
                build_central_header(
                    b"dds/textures/highres/wall_bc7.dds",
                    8,
                    0,
                    m2_crc,
                    len(m2_comp),
                    len(m2_data),
                    off2,
                    force_zip64=True,
                ),
                build_central_header(
                    b"dds/textures/highres/dd_past4gb.dds",
                    8,
                    8,
                    m3_crc,
                    len(m3_comp),
                    len(m3_data),
                    off3,
                ),
            ]
        )
        f.write(cd6)
        f.write(build_eocd(4, len(cd6), cd_off6, comment=b"over-4gb-zip64-comment"))
    fixtures["over4gb"] = p6

    # 7. Corrupt / adversarial fixtures
    # 7a. Entry count allocation bomb (claims 1,000,000 entries in a tiny CD)
    p_bomb = work_dir / "bad_entry_bomb.pk4"
    p_bomb.write_bytes(build_eocd(1000000, 100, 0, force_zip64=True))
    fixtures["bad_entry_bomb"] = p_bomb

    # 7b. Missing ZIP64 extra field when CD offset is sentinel 0xFFFFFFFF
    p_noextra = work_dir / "bad_missing_z64_extra.pk4"
    lh_ne = build_local_header(b"x.txt", 0, 0, 0, 0, 0)
    # Manually craft CD entry with offset = 0xFFFFFFFF and sizeExtra = 0
    cd_ne = struct.pack(
        "<IHHHHHHIIIHHHHHII",
        0x02014B50, 45, 45, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0xFFFFFFFF
    ) + b"x.txt"
    p_noextra.write_bytes(lh_ne + cd_ne + build_eocd(1, len(cd_ne), len(lh_ne)))
    fixtures["bad_missing_z64_extra"] = p_noextra

    # 7c. Stored entry with mismatched compressed/uncompressed sizes
    p_store_mismatch = work_dir / "bad_store_mismatch.pk4"
    lh_sm = build_local_header(b"m.txt", 0, 0, 0, 4, 8) + b"1234"
    cd_sm = build_central_header(b"m.txt", 0, 0, 0, 4, 8, 0)
    p_store_mismatch.write_bytes(lh_sm + cd_sm + build_eocd(1, len(cd_sm), len(lh_sm)))
    fixtures["bad_store_mismatch"] = p_store_mismatch

    # 7d. Encrypted entry (bit 0 set)
    p_enc = work_dir / "bad_encrypted.pk4"
    ed = b"secret"
    ecrc = zlib.crc32(ed) & 0xFFFFFFFF
    lh_enc = build_local_header(b"enc.txt", 0, 1, ecrc, len(ed), len(ed)) + ed
    cd_enc = build_central_header(b"enc.txt", 0, 1, ecrc, len(ed), len(ed), 0)
    p_enc.write_bytes(lh_enc + cd_enc + build_eocd(1, len(cd_enc), len(lh_enc)))
    fixtures["bad_encrypted"] = p_enc

    # 7e. Bad CRC-32
    p_crc = work_dir / "bad_crc.pk4"
    cd_data = b"good bytes wrong crc"
    wrong_crc = ((zlib.crc32(cd_data) ^ 0x12345678) & 0xFFFFFFFF)
    lh_crc = build_local_header(b"crc.txt", 0, 0, wrong_crc, len(cd_data), len(cd_data)) + cd_data
    cd_crc = build_central_header(b"crc.txt", 0, 0, wrong_crc, len(cd_data), len(cd_data), 0)
    p_crc.write_bytes(lh_crc + cd_crc + build_eocd(1, len(cd_crc), len(lh_crc)))
    fixtures["bad_crc"] = p_crc

    # 7f. Multi-disk ZIP64 archive (total_disks = 2)
    p_multidisk = work_dir / "bad_multidisk.pk4"
    p_multidisk.write_bytes(build_eocd(0, 0, 0, force_zip64=True, total_disks=2))
    fixtures["bad_multidisk"] = p_multidisk

    # 7g. Truncated payload extending past EOF
    p_trunc = work_dir / "bad_truncated_payload.pk4"
    lh_tr = build_local_header(b"tr.txt", 0, 0, 0, 500, 500) + b"short"
    cd_tr = build_central_header(b"tr.txt", 0, 0, 0, 500, 500, 0)
    p_trunc.write_bytes(lh_tr + cd_tr + build_eocd(1, len(cd_tr), len(lh_tr)))
    fixtures["bad_truncated_payload"] = p_trunc

    # 7h. Truncated deflate stream (must return error, never loop forever)
    p_bad_def = work_dir / "bad_truncated_deflate.pk4"
    bad_comp = b"\x00\x10\x00\xef\xffABC"  # claims 16-byte BTYPE=00 block, only 3 bytes follow
    lh_bd = build_local_header(b"bd.txt", 8, 0, 0, len(bad_comp), 16) + bad_comp
    cd_bd = build_central_header(b"bd.txt", 8, 0, 0, len(bad_comp), 16, 0)
    p_bad_def.write_bytes(lh_bd + cd_bd + build_eocd(1, len(cd_bd), len(lh_bd)))
    fixtures["bad_truncated_deflate"] = p_bad_def

    return fixtures


ZLIB_NG_SHIM = r'''
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define Z_OK            0
#define Z_STREAM_END    1
#define Z_ERRNO        (-1)
#define Z_DATA_ERROR   (-3)
#define Z_BUF_ERROR    (-5)
#define Z_DEFLATED      8
#define Z_SYNC_FLUSH    2
#define MAX_WBITS       15

typedef void *(*alloc_func)(void *, unsigned int, unsigned int);
typedef void (*free_func)(void *, void *);

struct internal_state {
	uint8_t header[5];
	uint32_t headerHave;
	uint32_t blockRemain;
	bool isFinal;
	bool inBlock;
};

typedef struct zng_stream_s {
	const uint8_t *next_in;
	uint32_t avail_in;
	size_t total_in;
	uint8_t *next_out;
	uint32_t avail_out;
	size_t total_out;
	const char *msg;
	struct internal_state *state;
	alloc_func zalloc;
	free_func zfree;
	void *opaque;
	int data_type;
	uint32_t adler;
	unsigned long reserved;
} zng_stream;

static inline int zng_inflateInit2(zng_stream *s, int windowBits) {
	if (!s || windowBits != -MAX_WBITS) return Z_DATA_ERROR;
	s->state = static_cast<internal_state *>(calloc(1, sizeof(internal_state)));
	return s->state ? Z_OK : Z_ERRNO;
}

static inline int zng_inflateEnd(zng_stream *s) {
	if (s && s->state) {
		free(s->state);
		s->state = nullptr;
	}
	return Z_OK;
}

static inline int zng_inflate(zng_stream *s, int) {
	if (!s || !s->state) return Z_DATA_ERROR;
	internal_state *st = s->state;
	bool progressed = false;
	while (s->avail_out > 0) {
		if (!st->inBlock) {
			while (st->headerHave < 5 && s->avail_in > 0) {
				st->header[st->headerHave++] = *s->next_in++;
				s->avail_in--;
				s->total_in++;
				progressed = true;
			}
			if (st->headerHave < 5) {
				return progressed ? Z_OK : Z_BUF_ERROR;
			}
			const uint8_t bhdr = st->header[0];
			if ((bhdr & 0x06u) != 0) return Z_DATA_ERROR; // BTYPE=00 only in shim
			const uint16_t len = static_cast<uint16_t>(st->header[1]) | (static_cast<uint16_t>(st->header[2]) << 8);
			const uint16_t nlen = static_cast<uint16_t>(st->header[3]) | (static_cast<uint16_t>(st->header[4]) << 8);
			if (static_cast<uint16_t>(len ^ 0xffffu) != nlen) return Z_DATA_ERROR;
			st->isFinal = (bhdr & 1u) != 0;
			st->blockRemain = len;
			st->inBlock = true;
			st->headerHave = 0;
			if (st->blockRemain == 0) {
				st->inBlock = false;
				if (st->isFinal) return Z_STREAM_END;
				continue;
			}
		}
		if (s->avail_in == 0) {
			return progressed ? Z_OK : Z_BUF_ERROR;
		}
		uint32_t take = st->blockRemain;
		if (s->avail_in < take) take = s->avail_in;
		if (s->avail_out < take) take = s->avail_out;
		memcpy(s->next_out, s->next_in, take);
		s->next_in += take;
		s->avail_in -= take;
		s->total_in += take;
		s->next_out += take;
		s->avail_out -= take;
		s->total_out += take;
		st->blockRemain -= take;
		progressed = true;
		if (st->blockRemain == 0) {
			st->inBlock = false;
			if (st->isFinal) return Z_STREAM_END;
		}
	}
	return Z_OK;
}

static inline uint32_t zng_crc32_z(uint32_t crc, const uint8_t *buf, size_t len) {
	if (!buf) return 0;
	crc = ~crc;
	for (size_t i = 0; i < len; ++i) {
		crc ^= buf[i];
		for (int b = 0; b < 8; ++b) {
			crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
		}
	}
	return ~crc;
}
'''

HARNESS_CPP = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>

static void *Mem_Alloc(size_t size) { return malloc(size ? size : 1); }
static void Mem_Free(void *ptr) { free(ptr); }

#include "Unzip.cpp"

static std::string ReadWholeCurrent(unzFile uf, uint64_t expectedSize) {
	assert(unzOpenCurrentFile(uf) == UNZ_OK);
	std::string out;
	out.reserve(static_cast<size_t>(expectedSize));
	char chunk[4096];
	for (;;) {
		const int got = unzReadCurrentFile(uf, chunk, sizeof(chunk));
		assert(got >= 0);
		if (got == 0) break;
		out.append(chunk, static_cast<size_t>(got));
	}
	assert(unzeof(uf) == 1);
	assert(static_cast<uint64_t>(unztell64(uf)) == expectedSize);
	assert(unzCloseCurrentFile(uf) == UNZ_OK);
	assert(out.size() == expectedSize);
	return out;
}

int main(int argc, char **argv) {
	assert(argc == 2);
	const std::string dir = argv[1];
	const auto path = [&](const char *name) { return dir + "/" + name; };

	// 1. Classic ZIP32: stored, deflated, data descriptor, empty, local extra + interleaved read, handle pool
	{
		const std::string p = path("classic.pk4");
		unzFile uf = unzOpen(p.c_str());
		assert(uf != nullptr);
		unz_global_info gi{};
		assert(unzGetGlobalInfo(uf, &gi) == UNZ_OK);
		assert(gi.number_entry == 4);
		assert(gi.size_comment == strlen("classic-global-comment"));
		char comment[64] = {};
		assert(unzGetGlobalComment(uf, comment, sizeof(comment)) == static_cast<int>(gi.size_comment));
		assert(strcmp(comment, "classic-global-comment") == 0);

		assert(unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzLocateFile(uf, "ALPHA/STORED.TXT", UNZ_NOTCASESENSITIVE) == UNZ_OK);
		unz_file_info fi{};
		char fname[128] = {};
		assert(unzGetCurrentFileInfo(uf, &fi, fname, sizeof(fname), nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(strcmp(fname, "alpha/stored.txt") == 0);

		// Verify unzGetLocalExtrafield mid-read restores compressed cursor cleanly
		assert(unzOpenCurrentFile(uf) == UNZ_OK);
		char head[16] = {};
		assert(unzReadCurrentFile(uf, head, sizeof(head)) == 16);
		char extra[32] = {};
		const int extraLen = unzGetLocalExtrafield(uf, extra, sizeof(extra));
		assert(extraLen == 10 && memcmp(extra, "LOCX\x04\x00" "ABCD", 10) == 0);
		std::string full(head, 16);
		char buf[1024];
		for (;;) {
			const int r = unzReadCurrentFile(uf, buf, sizeof(buf));
			assert(r >= 0);
			if (r == 0) break;
			full.append(buf, static_cast<size_t>(r));
		}
		assert(unzCloseCurrentFile(uf) == UNZ_OK);
		assert(full.size() == fi.uncompressed_size);
		assert(full.substr(0, 33) == "Hello classic stored PK4 payload!");

		assert(unzLocateFile(uf, "beta/deflated.txt", UNZ_CASESENSITIVE) == UNZ_OK);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		const std::string beta = ReadWholeCurrent(uf, fi.uncompressed_size);
		assert(beta.find("Deflated RFC1951 BTYPE00 payload") == 0);

		assert(unzLocateFile(uf, "gamma/dd.txt", UNZ_CASESENSITIVE) == UNZ_OK);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(ReadWholeCurrent(uf, fi.uncompressed_size) == "Data-descriptor (bit 3) member payload");

		assert(unzLocateFile(uf, "delta/empty.txt", UNZ_CASESENSITIVE) == UNZ_OK);
		assert(ReadWholeCurrent(uf, 0).empty());

		// Lock-free memory-mapped concurrent reopen stress test (64-bit)
		if (sizeof(void *) >= 8) {
			assert(unzIsMemoryMapped(uf));
			uint64_t betaPos = 0;
			assert(unzLocateFile(uf, "beta/deflated.txt", UNZ_CASESENSITIVE) == UNZ_OK);
			assert(unzGetCurrentFileInfoPosition(uf, &betaPos) == UNZ_OK);
			std::vector<std::thread> workers;
			for (int t = 0; t < 16; ++t) {
				workers.emplace_back([&, betaPos]() {
					for (int iter = 0; iter < 64; ++iter) {
						unzFile r = unzReOpen(p.c_str(), uf);
						assert(r != nullptr);
						assert(unzIsMemoryMapped(r));
						assert(unzSetCurrentFileInfoPosition(r, betaPos) == UNZ_OK);
						assert(ReadWholeCurrent(r, beta.size()) == beta);
						assert(unzClose(r) == UNZ_OK);
					}
				});
			}
			for (auto &w : workers) {
				w.join();
			}
		}

		// Handle reuse pool round-trip (fallback FILE* path with memory mapping disabled)
		unzSetMemoryMapping(false);
		unzSetHandleReuse(true);
		unzFile ufFile = unzOpen(p.c_str());
		assert(ufFile != nullptr);
		assert(!unzIsMemoryMapped(ufFile));
		assert(unzGoToFirstFile(ufFile) == UNZ_OK);
		uint64_t betaPos = 0;
		assert(unzLocateFile(ufFile, "beta/deflated.txt", UNZ_CASESENSITIVE) == UNZ_OK);
		assert(unzGetCurrentFileInfoPosition(ufFile, &betaPos) == UNZ_OK);
		unzFile r1 = unzReOpen(p.c_str(), ufFile);
		assert(r1 != nullptr);
		assert(!unzIsMemoryMapped(r1));
		assert(unzSetCurrentFileInfoPosition(r1, betaPos) == UNZ_OK);
		assert(ReadWholeCurrent(r1, beta.size()) == beta);
		assert(unzClose(r1) == UNZ_OK);
		unzFile r2 = unzReOpen(p.c_str(), ufFile);
		assert(r2 != nullptr);
		assert(unzSetCurrentFileInfoPosition(r2, betaPos) == UNZ_OK);
		assert(ReadWholeCurrent(r2, beta.size()) == beta);
		assert(unzClose(r2) == UNZ_OK);
		unzReleaseIdleHandles(p.c_str());
		assert(unzClose(ufFile) == UNZ_OK);
		unzSetMemoryMapping(true);
		assert(unzClose(uf) == UNZ_OK);
	}

	// 2. Empty ZIP32 archive (EOCD at offset 0)
	{
		unzFile uf = unzOpen(path("empty.pk4").c_str());
		assert(uf != nullptr);
		unz_global_info gi{};
		assert(unzGetGlobalInfo(uf, &gi) == UNZ_OK);
		assert(gi.number_entry == 0);
		assert(unzGoToFirstFile(uf) == UNZ_END_OF_LIST_OF_FILE);
		assert(unzClose(uf) == UNZ_OK);
	}

	// 3. Max-length 65,535-byte global comment containing fake EOCD signature
	{
		unzFile uf = unzOpen(path("max_comment.pk4").c_str());
		assert(uf != nullptr);
		unz_global_info gi{};
		assert(unzGetGlobalInfo(uf, &gi) == UNZ_OK);
		assert(gi.number_entry == 1 && gi.size_comment == 65535);
		assert(unzGoToFirstFile(uf) == UNZ_OK);
		assert(ReadWholeCurrent(uf, strlen("max-comment-member")) == "max-comment-member");
		assert(unzClose(uf) == UNZ_OK);
	}

	// 4. >65,535-entry ZIP64 archive (70,000 entries)
	{
		unzFile uf = unzOpen(path("many_entries_zip64.pk4").c_str());
		assert(uf != nullptr);
		unz_global_info gi{};
		assert(unzGetGlobalInfo(uf, &gi) == UNZ_OK);
		assert(gi.number_entry == 70000);
		assert(unzGoToFirstFile(uf) == UNZ_OK);
		uint64_t count = 1;
		while (unzGoToNextFile(uf) == UNZ_OK) {
			++count;
		}
		assert(count == 70000);
		char lastName[64] = {};
		unz_file_info lastInfo{};
		assert(unzGetCurrentFileInfo(uf, &lastInfo, lastName, sizeof(lastName), nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(strcmp(lastName, "e/69999.txt") == 0);
		uint64_t lastPos = 0;
		assert(unzGetCurrentFileInfoPosition(uf, &lastPos) == UNZ_OK);
		assert(ReadWholeCurrent(uf, lastInfo.uncompressed_size) == "entry-69999-zip64-verified");
		// Seek directly back to entry #69,999 from start
		assert(unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzSetCurrentFileInfoPosition(uf, lastPos) == UNZ_OK);
		assert(ReadWholeCurrent(uf, lastInfo.uncompressed_size) == "entry-69999-zip64-verified");
		assert(unzClose(uf) == UNZ_OK);
	}

	// 5. SFX ZIP64 archive with non-zero byte_before_the_zipfile
	{
		unzFile uf = unzOpen(path("sfx_zip64.pk4").c_str());
		assert(uf != nullptr);
		assert(static_cast<unz_s *>(uf)->is_zip64);
		assert(static_cast<unz_s *>(uf)->byte_before_the_zipfile == 128);
		assert(unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzOpenCurrentFile(uf) == UNZ_OK);
		char sfxExtra[64] = {};
		const int extraRead = unzGetLocalExtrafield(uf, sfxExtra, sizeof(sfxExtra));
		assert(extraRead >= 8 && memcmp(sfxExtra, "SX\x04\x00" "1234", 8) == 0);
		char payload[64] = {};
		const int got = unzReadCurrentFile(uf, payload, sizeof(payload));
		assert(got == static_cast<int>(strlen("Payload inside SFX ZIP64 archive")));
		assert(memcmp(payload, "Payload inside SFX ZIP64 archive", static_cast<size_t>(got)) == 0);
		assert(unzCloseCurrentFile(uf) == UNZ_OK);
		assert(unzClose(uf) == UNZ_OK);
	}

	// 6. >4.2 GiB sparse ZIP64 archive (members at 0, 2.5 GiB, 4.125 GiB, and DD past 4.125 GiB; CD > 4 GiB)
	{
		const std::string p = path("over4gb_zip64.pk4");
		unzFile uf = unzOpen(p.c_str());
		assert(uf != nullptr);
		unz_s *us = static_cast<unz_s *>(uf);
		assert(us->is_zip64);
		assert(us->file_size > 0x108000000ULL);
		assert(us->offset_central_dir > 0xFFFFFFFFULL);

		unz_global_info gi{};
		assert(unzGetGlobalInfo(uf, &gi) == UNZ_OK);
		assert(gi.number_entry == 4);
		char comment[64] = {};
		assert(unzGetGlobalComment(uf, comment, sizeof(comment)) == static_cast<int>(strlen("over-4gb-zip64-comment")));
		assert(strcmp(comment, "over-4gb-zip64-comment") == 0);

		assert(unzGoToFirstFile(uf) == UNZ_OK);
		uint64_t pos0 = 0, pos1 = 0, pos2 = 0, pos3 = 0;
		unz_file_info fi{};

		assert(unzGetCurrentFileInfoPosition(uf, &pos0) == UNZ_OK && pos0 > 0xFFFFFFFFULL);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(ReadWholeCurrent(uf, fi.uncompressed_size) == "member-at-0-bytes");

		assert(unzGoToNextFile(uf) == UNZ_OK);
		assert(unzGetCurrentFileInfoPosition(uf, &pos1) == UNZ_OK && pos1 > pos0);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		const std::string m1 = ReadWholeCurrent(uf, fi.uncompressed_size);
		assert(m1.size() == 32 * 32 && m1.substr(0, 32) == "member-past-2gb-stored-boundary-");

		assert(unzGoToNextFile(uf) == UNZ_OK);
		assert(unzGetCurrentFileInfoPosition(uf, &pos2) == UNZ_OK && pos2 > pos1);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(us->cur_file_info_internal.offset_curfile == 0x108000000ULL);
		const std::string m2 = ReadWholeCurrent(uf, fi.uncompressed_size);
		assert(m2.size() == 48 * 64 && m2.substr(0, 48) == "member-past-4gb-zip64-deflated-bc7-texture-pack!");

		assert(unzGoToNextFile(uf) == UNZ_OK);
		assert(unzGetCurrentFileInfoPosition(uf, &pos3) == UNZ_OK && pos3 > pos2);
		assert(unzGetCurrentFileInfo(uf, &fi, nullptr, 0, nullptr, 0, nullptr, 0) == UNZ_OK);
		assert(ReadWholeCurrent(uf, fi.uncompressed_size) == "member-past-4gb-zip64-data-descriptor");
		assert(unzGoToNextFile(uf) == UNZ_END_OF_LIST_OF_FILE);

		// Reopen via handle pool and seek directly to >4 GiB central-directory offset
		unzFile r = unzReOpen(p.c_str(), uf);
		assert(r != nullptr);
		assert(unzSetCurrentFileInfoPosition(r, pos2) == UNZ_OK);
		assert(unzOpenCurrentFile(r) == UNZ_OK);
		char z6Extra[64] = {};
		const int z6ExtraLen = unzGetLocalExtrafield(r, z6Extra, sizeof(z6Extra));
		assert(z6ExtraLen >= 8 && memcmp(z6Extra, "Z6\x04\x00" "HI64", 8) == 0);
		std::string m2Reopen;
		char chunk[512];
		for (;;) {
			const int got = unzReadCurrentFile(r, chunk, sizeof(chunk));
			assert(got >= 0);
			if (got == 0) break;
			m2Reopen.append(chunk, static_cast<size_t>(got));
		}
		assert(unzCloseCurrentFile(r) == UNZ_OK);
		assert(m2Reopen == m2);

		// Out-of-bounds central directory seek must fail and clear current_file_ok
		assert(unzSetCurrentFileInfoPosition(r, pos0 - 1) == UNZ_BADZIPFILE);
		assert(!static_cast<unz_s *>(r)->current_file_ok);
		assert(unzSetCurrentFileInfoPosition(r, us->offset_central_dir + us->size_central_dir) == UNZ_BADZIPFILE);
		assert(!static_cast<unz_s *>(r)->current_file_ok);

		assert(unzClose(r) == UNZ_OK);
		unzReleaseIdleHandles(p.c_str());
		assert(unzClose(uf) == UNZ_OK);
	}

	// 7. Corrupt / adversarial archive rejections
	{
		// Entry-count bomb rejected at open
		assert(unzOpen(path("bad_entry_bomb.pk4").c_str()) == nullptr);
		// Multi-disk ZIP64 rejected at open
		assert(unzOpen(path("bad_multidisk.pk4").c_str()) == nullptr);

		// Missing ZIP64 extra field rejected when reading entry
		unzFile uf = unzOpen(path("bad_missing_z64_extra.pk4").c_str());
		assert(uf != nullptr);
		assert(unzGoToFirstFile(uf) == UNZ_BADZIPFILE);
		assert(unzClose(uf) == UNZ_OK);

		// Stored size mismatch rejected on open
		uf = unzOpen(path("bad_store_mismatch.pk4").c_str());
		assert(uf != nullptr && unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzOpenCurrentFile(uf) == UNZ_BADZIPFILE);
		assert(unzClose(uf) == UNZ_OK);

		// Encrypted entry rejected on open
		uf = unzOpen(path("bad_encrypted.pk4").c_str());
		assert(uf != nullptr && unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzOpenCurrentFile(uf) == UNZ_BADZIPFILE);
		assert(unzClose(uf) == UNZ_OK);

		// Bad CRC-32 caught on close
		uf = unzOpen(path("bad_crc.pk4").c_str());
		assert(uf != nullptr && unzGoToFirstFile(uf) == UNZ_OK && unzOpenCurrentFile(uf) == UNZ_OK);
		char tmp[64];
		assert(unzReadCurrentFile(uf, tmp, sizeof(tmp)) == 20);
		assert(unzCloseCurrentFile(uf) == UNZ_CRCERROR);
		assert(unzClose(uf) == UNZ_OK);

		// Truncated payload extending past EOF rejected on open
		uf = unzOpen(path("bad_truncated_payload.pk4").c_str());
		assert(uf != nullptr && unzGoToFirstFile(uf) == UNZ_OK);
		assert(unzOpenCurrentFile(uf) == UNZ_BADZIPFILE);
		assert(unzClose(uf) == UNZ_OK);

		// Truncated deflate stream returns negative error instead of hanging
		uf = unzOpen(path("bad_truncated_deflate.pk4").c_str());
		assert(uf != nullptr && unzGoToFirstFile(uf) == UNZ_OK && unzOpenCurrentFile(uf) == UNZ_OK);
		const int r = unzReadCurrentFile(uf, tmp, 16);
		assert(r < 0);
		assert(unzCloseCurrentFile(uf) == UNZ_OK);
		assert(unzClose(uf) == UNZ_OK);
	}

	puts("zip64_container_contract: PASS (ZIP32, empty, max-comment, 70k-entry ZIP64, SFX ZIP64, >4 GiB sparse ZIP64, adversarial)");
	return 0;
}
'''


def run_behavioral_suite(sanitize: bool) -> None:
    compiler = next((path for name in ("clang++", "g++", "c++") if (path := shutil.which(name))), None)
    if compiler is None:
        raise RuntimeError("A C++ compiler (clang++/g++/c++) is required")

    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="zip64-test-", dir=ROOT / ".tmp") as tmp:
        tmp_path = Path(tmp)
        shim_dir = tmp_path / "inc"
        shim_dir.mkdir()
        (shim_dir / "zlib-ng.h").write_text(ZLIB_NG_SHIM, encoding="utf-8")

        fixtures_dir = tmp_path / "fixtures"
        fixtures_dir.mkdir()
        create_fixtures(fixtures_dir)

        harness_cpp = tmp_path / "zip64_harness.cpp"
        harness_cpp.write_text(HARNESS_CPP, encoding="utf-8")
        binary = tmp_path / ("zip64_harness.exe" if os.name == "nt" else "zip64_harness")

        flags = [
            "-std=c++20",
            # the reopen stress test starts std::threads (pthread_create sits in
            # libpthread before glibc 2.34)
            "-pthread",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-Wno-unused-function",
            "-D_CRT_SECURE_NO_WARNINGS",
            "-I",
            str(shim_dir),
            "-I",
            str(ROOT / "src" / "framework"),
        ]
        if sanitize:
            flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]

        subprocess.run([compiler, *flags, str(harness_cpp), "-o", str(binary)], check=True)
        subprocess.run([str(binary), str(fixtures_dir)], check=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()

    check_source_contracts()
    run_behavioral_suite(args.sanitize)


if __name__ == "__main__":
    main()
