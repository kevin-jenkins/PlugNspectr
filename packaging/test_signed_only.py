"""Tests for signed_only.py: python3 packaging/test_signed_only.py (as a file, not -m unittest,
where a "packaging" module installed from PyPI would be imported instead of this folder)."""
import os
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import signed_only as so  # noqa: E402

PE = 0x80


def unsigned_dll(size=4096, fill=0x11):
    """A minimal PE32+ image: MZ, the PE offset, the signature, the optional header magic."""
    d = bytearray([fill]) * size
    d[0:2] = b"MZ"
    struct.pack_into("<I", d, 0x3C, PE)
    d[PE:PE + 4] = b"PE\0\0"
    struct.pack_into("<H", d, PE + 24, 0x20B)
    struct.pack_into("<I", d, PE + so._CHECKSUM, 0)
    struct.pack_into("<II", d, PE + so._SECURITY, 0, 0)
    return bytes(d)


def certificate(der=b"\x30\x82" + b"\x01" * 997):
    """One WIN_CERTIFICATE (revision 2.0, PKCS#7) around der, padded to 8 bytes as signtool does."""
    body = struct.pack("<IHH", 8 + len(der), 0x0200, 0x0002) + der
    return body + b"\0" * (-len(body) % 8)


def sign(dll, table=None, pad=0):
    """dll as signtool leaves it: padded, a certificate table appended, the header filled in."""
    table = certificate() if table is None else table
    d = bytearray(dll) + b"\0" * pad
    off = len(d)
    d += table
    struct.pack_into("<II", d, PE + so._SECURITY, off, len(table))
    struct.pack_into("<I", d, PE + so._CHECKSUM, 0x12345)
    return bytes(d)


class Zips:
    def __init__(self, old, new):
        self.tmp = tempfile.TemporaryDirectory()
        self.old, self.new = (os.path.join(self.tmp.name, n) for n in ("old.zip", "new.zip"))
        for path, entries in ((self.old, old), (self.new, new)):
            with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
                for name, data in entries:
                    z.writestr(name, data)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.tmp.cleanup()


DLL = "S/Biltroy Scope.vst3/Contents/x86_64-win/Biltroy Scope.vst3"
TXT = "S/INSTALL.txt"


class SignedOnly(unittest.TestCase):
    def check(self, old, new):
        with Zips(old, new) as z:
            return so.check(z.old, z.new)

    def test_a_signature_added_passes(self):
        d = unsigned_dll()
        self.assertEqual(self.check([(TXT, b"hi"), (DLL, d)], [(TXT, b"hi"), (DLL, sign(d))]), [DLL])

    def test_padding_before_the_table_passes(self):
        d = unsigned_dll(size=4093)
        self.assertEqual(self.check([(DLL, d)], [(DLL, sign(d, pad=3))]), [DLL])

    def test_identical_zips_replace_nothing(self):
        d = unsigned_dll()
        with self.assertRaisesRegex(so.NotSignedOnly, "nothing to replace"):
            self.check([(DLL, d)], [(DLL, d)])

    def test_a_code_change_fails(self):
        d = unsigned_dll()
        s = bytearray(sign(d))
        s[2000] ^= 1
        with self.assertRaisesRegex(so.NotSignedOnly, "differs, not only its signature"):
            self.check([(DLL, d)], [(DLL, bytes(s))])

    def test_another_changed_file_fails(self):
        d = unsigned_dll()
        with self.assertRaisesRegex(so.NotSignedOnly, "isn't a PE32\\+ binary"):
            self.check([(TXT, b"hi"), (DLL, d)], [(TXT, b"ho"), (DLL, sign(d))])

    def test_a_different_entry_list_fails(self):
        d = unsigned_dll()
        with self.assertRaisesRegex(so.NotSignedOnly, "entries differ"):
            self.check([(DLL, d)], [(DLL, sign(d)), (TXT, b"extra")])

    def test_a_binary_already_signed_fails(self):
        s = sign(unsigned_dll())
        with self.assertRaisesRegex(so.NotSignedOnly, "already signed"):
            self.check([(DLL, s)], [(DLL, sign(s))])

    def test_bytes_hidden_in_the_padding_fail(self):
        d = unsigned_dll(size=4093)
        s = bytearray(sign(d, pad=3))
        s[4094] = 7
        with self.assertRaisesRegex(so.NotSignedOnly, "padding"):
            self.check([(DLL, d)], [(DLL, bytes(s))])

    def test_a_table_not_at_the_end_fails(self):
        d = unsigned_dll()
        s = sign(d) + b"\0" * 8
        with self.assertRaisesRegex(so.NotSignedOnly, "no certificate table at the end"):
            self.check([(DLL, d)], [(DLL, s)])

    def test_a_table_that_isnt_a_win_certificate_fails(self):
        d = unsigned_dll()
        with self.assertRaisesRegex(so.NotSignedOnly, "isn't one PKCS#7 WIN_CERTIFICATE"):
            self.check([(DLL, d)], [(DLL, sign(d, table=b"MZ" + b"\x01" * 998))])

    def test_bytes_after_the_certificate_fail(self):
        d = unsigned_dll()
        cert = bytearray(certificate())
        cert[-1] = 9
        with self.assertRaisesRegex(so.NotSignedOnly, "bytes follow it"):
            self.check([(DLL, d)], [(DLL, sign(d, table=bytes(cert)))])

    def test_a_huge_table_fails(self):
        d = unsigned_dll()
        with self.assertRaisesRegex(so.NotSignedOnly, "certificate table, over"):
            self.check([(DLL, d)], [(DLL, sign(d, table=certificate(b"\x30" + b"\x01" * 70000)))])

    def test_an_image_without_a_security_directory_fails(self):
        d = bytearray(unsigned_dll())
        struct.pack_into("<I", d, PE + so._RVA_COUNT, 4)
        with self.assertRaisesRegex(so.NotSignedOnly, "isn't a PE32\\+ binary"):
            self.check([(DLL, bytes(d))], [(DLL, sign(bytes(d)))])

    def test_a_prefix_before_the_first_entry_fails(self):
        d = unsigned_dll()
        with Zips([(DLL, d)], [(DLL, sign(d))]) as z:
            with open(z.new, "rb") as f:
                body = f.read()
            with open(z.new, "wb") as f:
                f.write(b"PK\x05\x06" + b"\0" * 60 + body)   # zipfile still reads it
            with self.assertRaises(so.NotSignedOnly):
                so.check(z.old, z.new)

    def test_a_new_comment_fails(self):
        d = unsigned_dll()
        with Zips([(DLL, d)], [(DLL, sign(d))]) as z:
            with zipfile.ZipFile(z.new, "a") as n:
                n.comment = b"payload"
            with self.assertRaisesRegex(so.NotSignedOnly, "comment changed"):
                so.check(z.old, z.new)

    def test_main_exit_codes(self):
        d = unsigned_dll()
        with Zips([(DLL, d)], [(DLL, sign(d))]) as z:
            self.assertEqual(so.main([z.old, z.new]), 0)
            self.assertEqual(so.main([z.new, z.old]), 1)
            self.assertEqual(so.main([z.old]), 2)


if __name__ == "__main__":
    unittest.main()
