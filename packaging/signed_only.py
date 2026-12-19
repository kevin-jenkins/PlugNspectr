#!/usr/bin/env python3
"""Whether a release zip differs from the one already out only by Authenticode signatures.

  signed_only.py OLD.zip NEW.zip

Publish downloads replaces a released file only when this passes. That's for a zip whose
Windows binaries were signed after it was released. It passes when:
  - both zips hold the same entries, in the same order;
  - every entry is byte-identical, except PE32+ binaries that were unsigned in OLD;
  - each such binary in NEW is OLD's bytes plus a certificate table appended at the end,
    with only the PE header's CheckSum and security directory filled in to point at it.
At least one entry must have changed, so a run that replaces nothing fails.

It doesn't judge the signature itself: that needs Windows, and the release workflow that
signed the binaries checked it there. It proves no code or other file changed.
"""
import struct
import sys
import zipfile

_PE32_PLUS = 0x20B
_CHECKSUM = 24 + 64     # from the PE signature: optional header + CheckSum
_RVA_COUNT = 24 + 108   # from the PE signature: optional header + NumberOfRvaAndSizes
_SECURITY = 24 + 144    # from the PE signature: optional header + DataDirectory[4]
_WIN_CERT_REVISION = 0x0200
_WIN_CERT_TYPE_PKCS = 0x0002
_MAX_TABLE = 64 * 1024  # a signature with its chain and timestamp is a few KB


class NotSignedOnly(Exception):
    pass


def _pe_offset(data):
    """The PE signature's offset in a PE32+ image, or None if data isn't one."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return None
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if pe + _SECURITY + 8 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        return None
    if struct.unpack_from("<H", data, pe + 24)[0] != _PE32_PLUS:
        return None
    if struct.unpack_from("<I", data, pe + _RVA_COUNT)[0] < 5:   # no security directory
        return None
    return pe


def _masked(data, pe, length):
    """data's first `length` bytes with the CheckSum and the security directory zeroed."""
    c, s = pe + _CHECKSUM, pe + _SECURITY
    return data[:c] + b"\0" * 4 + data[c + 4:s] + b"\0" * 8 + data[s + 8:length]


def check_signed_binary(name, old, new):
    """Raise unless new is old (an unsigned PE32+ image) plus an Authenticode certificate table."""
    pe = _pe_offset(old)
    if pe is None:
        raise NotSignedOnly(f"{name} changed and isn't a PE32+ binary")
    if struct.unpack_from("<II", old, pe + _SECURITY) != (0, 0):
        raise NotSignedOnly(f"{name} was already signed in the released zip")
    if _pe_offset(new) != pe:
        raise NotSignedOnly(f"{name}'s PE header moved")
    off, size = struct.unpack_from("<II", new, pe + _SECURITY)
    if size == 0 or off < len(old) or len(new) != off + size:
        raise NotSignedOnly(f"{name}: no certificate table at the end (offset {off}, size {size}, "
                            f"{len(old)} -> {len(new)} bytes)")
    if any(new[len(old):off]):
        raise NotSignedOnly(f"{name}: the padding before the certificate table isn't zeros")
    _check_certificate_table(name, new[off:], size)
    if _masked(old, pe, len(old)) != _masked(new, pe, len(old)):
        raise NotSignedOnly(f"{name}'s code or data differs, not only its signature")


def _check_certificate_table(name, table, size):
    """Raise unless table is one WIN_CERTIFICATE holding a PKCS#7 signature, as signtool writes."""
    if size > _MAX_TABLE:
        raise NotSignedOnly(f"{name}: a {size}-byte certificate table, over {_MAX_TABLE}")
    length, revision, kind = struct.unpack_from("<IHH", table, 0) if size >= 8 else (0, 0, 0)
    if revision != _WIN_CERT_REVISION or kind != _WIN_CERT_TYPE_PKCS or not 8 < length <= size or size - length > 7:
        raise NotSignedOnly(f"{name}: the certificate table isn't one PKCS#7 WIN_CERTIFICATE")
    if table[8:9] != b"\x30" or any(table[length:]):
        raise NotSignedOnly(f"{name}: the certificate isn't DER, or bytes follow it")


def _check_container(old_zip, new_zip):
    """Raise unless both zips start with their first entry and carry the same comment: no bytes
    outside the entries (a prefix, a comment) that an extractor wouldn't show."""
    with open(new_zip, "rb") as f:
        if f.read(4) != b"PK\x03\x04":
            raise NotSignedOnly("the new zip doesn't start with its first entry")
    with zipfile.ZipFile(old_zip) as o, zipfile.ZipFile(new_zip) as n:
        if o.comment != n.comment:
            raise NotSignedOnly("the zip's comment changed")
        ends = sorted((i.header_offset, i.compress_size) for i in n.infolist())
        central = n.start_dir
    pos = 0
    with open(new_zip, "rb") as f:
        for off, csize in ends:
            if off != pos:
                raise NotSignedOnly(f"bytes between the entries at {pos}..{off}")
            f.seek(off + 26)
            nlen, xlen = struct.unpack("<HH", f.read(4))
            pos = off + 30 + nlen + xlen + csize
            f.seek(pos)
            if f.read(4) == b"PK\x07\x08":      # a data descriptor (sizes after the data)
                pos += 16
    if pos != central:
        raise NotSignedOnly(f"bytes between the last entry and the directory at {pos}..{central}")


def check(old_zip, new_zip):
    """Raise NotSignedOnly unless new_zip is old_zip with only signatures added. Returns the
    names of the binaries that were signed."""
    with zipfile.ZipFile(old_zip) as o, zipfile.ZipFile(new_zip) as n:
        a, b = [i.filename for i in o.infolist()], [i.filename for i in n.infolist()]
        if a != b:
            raise NotSignedOnly(f"the entries differ: {a} -> {b}")
        signed = []
        for name in a:
            old, new = o.read(name), n.read(name)
            if old != new:
                check_signed_binary(name, old, new)
                signed.append(name)
    if not signed:
        raise NotSignedOnly("the zips are identical: nothing to replace")
    _check_container(old_zip, new_zip)
    return signed


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 2:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    try:
        for name in check(args[0], args[1]):
            print(f"signed, nothing else changed: {name}")
    except (NotSignedOnly, zipfile.BadZipFile) as e:
        print(f"signed_only: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
