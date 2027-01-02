#!/usr/bin/env python3
"""Small deterministic release archive regression, without building Raven."""
import importlib.util
import os
from pathlib import Path, PureWindowsPath
import struct
import sys
import tarfile
import tempfile
import time
import unittest
from unittest import mock
import zipfile

# Do not write Python bytecode into the source checkout during CTest.
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location(
    "package_release", Path(__file__).resolve().parents[2] / "scripts" / "package_release.py")
package_release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package_release)


class PackageArchiveTest(unittest.TestCase):
    def test_windows_install_report(self):
        expected_bin = PureWindowsPath(r"C:\Users\RunnerAdmin\AppData\Local\Temp\installed Raven\bin")
        expected_stdlib = expected_bin.parent / "stdlib"
        # Simulate provider-resolved short-name aliases and console coloring;
        # actual Windows package verification uses the real filesystem.
        reported_bin = PureWindowsPath(r"c:\Users\RUNNER~1\AppData\Local\Temp\installed Raven\bin")
        reported_stdlib = reported_bin.parent / "stdlib"
        report = (f"Raven 1.4.0\r\n\x1b[32mRaven installed to {reported_bin}. "
                  f"Standard library: {reported_stdlib}\x1b[0m\r\n")
        self.assertNotIn(f"Raven installed to {expected_bin}.", report)
        with mock.patch.object(package_release.os.path, "samefile", side_effect=[True, True]) as identity:
            package_release.verify_windows_install_report(report, expected_bin, expected_stdlib)
            self.assertEqual(identity.call_args_list,
                             [mock.call(reported_bin, expected_bin), mock.call(reported_stdlib, expected_stdlib)])
        for bad in ("Raven 1.4.0", report + report,
                    r"Raven installed to ..\installed Raven\bin. Standard library: C:\Raven\stdlib",
                    r"Raven installed to C:bin. Standard library: C:\Raven\stdlib",
                    r"Raven installed to C:\Raven\bin. Standard library: \Raven\stdlib"):
            with self.subTest(bad=bad), mock.patch.object(package_release.os.path, "samefile", return_value=True):
                with self.assertRaises(RuntimeError):
                    package_release.verify_windows_install_report(bad, expected_bin, expected_stdlib)
        for checks in ([False], [True, False], [OSError("missing")]):
            with self.subTest(checks=checks), mock.patch.object(package_release.os.path, "samefile", side_effect=checks):
                with self.assertRaises(RuntimeError):
                    package_release.verify_windows_install_report(report, expected_bin, expected_stdlib)
        if os.name == "nt":
            # This block uses the actual Windows filesystem when CI runs it.
            with tempfile.TemporaryDirectory() as tmp:
                bin_dir, stdlib_dir = Path(tmp) / "bin", Path(tmp) / "stdlib"
                bin_dir.mkdir()
                stdlib_dir.mkdir()
                actual = f"Raven installed to {bin_dir}. Standard library: {stdlib_dir}"
                package_release.verify_windows_install_report(actual, bin_dir, stdlib_dir)
                with self.assertRaises(RuntimeError):
                    package_release.verify_windows_install_report(actual, stdlib_dir, bin_dir)

    def stage(self, parent, timestamp, reverse):
        package = parent / "raven-v1.2.3-example"
        paths = [("bin/tool", b"binary\x00\xff", 0o755),
                 ("docs/nested note.txt", b"hello", 0o644),
                 ("docs/caf\u00e9.txt", b"UTF-8", 0o644)]
        for name, content, mode in reversed(paths) if reverse else paths:
            path = package / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            path.chmod(mode)
        (package / "empty").mkdir()
        for path in [package, *package.rglob("*")]:
            os.utime(path, (timestamp, timestamp))
        return package

    def test_stable_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            first = self.stage(root / "a", 1700000000, False)
            second = self.stage(root / "b", 1710000000, True)
            for extension, zip_format in [("zip", True), ("tar.gz", False)]:
                with self.subTest(extension=extension):
                    archive_a = root / ("one." + extension)
                    archive_b = root / ("two." + extension)
                    epoch = 1701234567
                    for package, archive in [(first, archive_a), (second, archive_b)]:
                        package_release.write_release_archive(package, archive, zip_format=zip_format, epoch=epoch)
                    self.assertEqual(archive_a.read_bytes(), archive_b.read_bytes())
                    expected = {
                        "raven-v1.2.3-example/" + str(p.relative_to(first)).replace(os.sep, "/"): p.read_bytes()
                        for p in first.rglob("*") if p.is_file()
                    }
                    if zip_format:
                        with zipfile.ZipFile(archive_a) as archive:
                            self.assertEqual({name: archive.read(name) for name in archive.namelist()}, expected)
                            self.assertEqual(archive.namelist(), sorted(expected))
                            for entry in archive.infolist():
                                self.assertEqual(entry.date_time, time.gmtime(epoch - 1)[:6])
                                self.assertEqual(entry.create_system, 3)
                                mode = 0o644 | ((first.parent / entry.filename).stat().st_mode & 0o111)
                                self.assertEqual((entry.external_attr >> 16) & 0o777, mode)
                            utf8 = archive.getinfo("raven-v1.2.3-example/docs/caf\u00e9.txt")
                            self.assertTrue(utf8.flag_bits & 0x800)
                    else:
                        header = archive_a.read_bytes()[:10]
                        self.assertEqual(struct.unpack_from("<I", header, 4)[0], epoch)
                        self.assertEqual(header[3] & 8, 0)  # no source/output filename
                        with tarfile.open(archive_a) as archive:
                            self.assertEqual({m.name: archive.extractfile(m).read() for m in archive if m.isfile()}, expected)
                            self.assertEqual(archive.getnames(), sorted(archive.getnames()))
                            for member in archive.getmembers():
                                self.assertEqual((member.uid, member.gid, member.uname, member.gname, member.mtime),
                                                 (0, 0, "", "", epoch))
                                mode = 0o755 if member.isdir() else 0o644 | ((first.parent / member.name).stat().st_mode & 0o111)
                                self.assertEqual(member.mode, mode)
                            self.assertTrue(archive.getmember("raven-v1.2.3-example/empty").isdir())

    def test_epoch_and_links(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertEqual(package_release.archive_epoch(), 0)
        with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1701234567"}):
            self.assertEqual(package_release.archive_epoch(), 1701234567)
        for value in ("-1", "no", "4294967296"):
            with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": value}):
                with self.assertRaises(ValueError):
                    package_release.archive_epoch()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            package = self.stage(root, 1700000000, False)
            archive = root / "early.zip"
            package_release.write_release_archive(package, archive, zip_format=True, epoch=0)
            with zipfile.ZipFile(archive) as zf:
                self.assertTrue(all(member.date_time == (1980, 1, 1, 0, 0, 0) for member in zf.infolist()))
            try:
                (package / "link").symlink_to(package / "bin" / "tool")
            except (OSError, NotImplementedError):
                return  # Windows may require symlink creation privileges.
            for zip_format in (False, True):
                with self.assertRaisesRegex(RuntimeError, "Unsupported release archive entry"):
                    package_release.write_release_archive(package, root / "bad", zip_format=zip_format, epoch=0)


if __name__ == "__main__":
    unittest.main()
