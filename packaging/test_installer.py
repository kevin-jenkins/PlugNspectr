"""Tests for the Windows installer: packaging/make-installer.ps1 and packaging/installer.iss.
Run: python packaging/test_installer.py (as a file, not -m unittest, where a "packaging"
module installed from PyPI would be imported instead of this folder). Windows only; elsewhere
every test is skipped.

- make-installer.ps1 runs for real under Windows PowerShell 5.1 with a STUB compiler (-Iscc a
  .cmd that records its arguments and behaves as STUB_MODE says): the defines, the manifest,
  the refusals, and the signed-uninstaller flow, where only an UNSIGNED uninstaller waiting
  for its signature makes exit 8 and any other compiler failure stays a failure.
- installer.iss is compiled with the REAL Inno Setup when it is installed (dummy bundles,
  never run), with and without the AAX, and read for what it promises.

packaging/installer_test.ps1 installs for real; the release runs it on a hosted runner.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "make-installer.ps1")
ISS = os.path.join(HERE, "installer.iss")
ON_WINDOWS = os.name == "nt"
VERSION = "2.0.2"
SETUP = f"BiltroyScope-{VERSION}-Windows-x64-Setup"
CID = "ABCDEF019182FAEB42696C7442536370"
VST3_DLL = r"Contents\x86_64-win\Biltroy Scope.vst3"
AAX_DLL = r"Contents\x64\Biltroy Scope.aaxplugin"

# The stub compiler (a PowerShell script started from a .cmd): writes its arguments one per
# line, then
#   wait    writes an unsigned uninstaller into SignedUninstallerDir and fails (as ISCC does)
#   signed  copies a signed program there under the uninstaller's name and fails
#   two     leaves two unsigned uninstallers and fails
#   fail    fails, leaving nothing
#   nosetup succeeds, writing nothing
#   ok      writes the setup into OutDir and succeeds
STUB = r"""
$args | Set-Content -Encoding utf8 $env:STUB_ARGS
function Value($name) { ($all | Where-Object { $_ -like "/D$name=*" }) -replace "^/D$name=", "" }
$all = $args
$dir = Value "SignedUninstallerDir"
switch ($env:STUB_MODE) {
    "wait"    { Set-Content (Join-Path $dir "uninst-6.7.3-abc.e32") "unsigned"; exit 2 }
    "two"     { Set-Content (Join-Path $dir "uninst-6.7.3-abc.e32") "a"; Set-Content (Join-Path $dir "uninst-6.7.3-def.e32") "b"; exit 2 }
    "signed"  { Copy-Item -LiteralPath $env:STUB_SIGNED (Join-Path $dir "uninst-6.7.3-abc.e32"); exit 2 }
    "fail"    { exit 2 }
    "nosetup" { exit 0 }
    default   { Set-Content (Join-Path (Value "OutDir") ((Value "OutputName") + ".exe")) "setup"; exit 0 }
}
"""


def powershell(*args, env=None):
    return subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", *args],
                          capture_output=True, text=True, env=env)


def versioned_dll(path, version):
    """A DLL whose Windows file version reads `version`, as the release build's binaries do
    (a tiny .NET library: csc writes its AssemblyFileVersion as the file version)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    src = f'[assembly: System.Reflection.AssemblyFileVersion("{version}")] public class ScopeStub {{}}'
    r = powershell("-Command", f"Add-Type -TypeDefinition '{src}' -OutputAssembly '{path}' -OutputType Library")
    assert r.returncode == 0 and os.path.isfile(path), r.stderr


def find_iscc():
    for c in (shutil.which("iscc"),
              os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Inno Setup 6", "ISCC.exe"),
              os.path.join(os.environ.get("ProgramFiles", ""), "Inno Setup 6", "ISCC.exe"),
              os.path.join(os.environ.get("LOCALAPPDATA", ""), "Programs", "Inno Setup 6", "ISCC.exe")):
        if c and os.path.isfile(c):
            return c
    return None


@unittest.skipUnless(ON_WINDOWS, "the installer is built on Windows")
class Tree(unittest.TestCase):
    """A throwaway build tree: build-release with the VST3 bundle, an out folder, the stub."""

    @classmethod
    def setUpClass(cls):
        cls.cache = tempfile.TemporaryDirectory()
        cls.dll = {v: os.path.join(cls.cache.name, v, "stub.dll") for v in (VERSION, "2.0.1")}
        for v, p in cls.dll.items():
            versioned_dll(p, v)

    @classmethod
    def tearDownClass(cls):
        cls.cache.cleanup()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.build = os.path.join(self.root, "build-release")
        self.vst3 = os.path.join(self.build, "BiltroyScope_artefacts", "Release", "VST3", "Biltroy Scope.vst3")
        self.vst3_bundle()
        self.out = os.path.join(self.root, "out")
        self.args_file = os.path.join(self.root, "stub-args.txt")
        stub_ps1 = os.path.join(self.root, "stub.ps1")
        with open(stub_ps1, "w", encoding="utf-8") as f:
            f.write(STUB)
        self.stub = os.path.join(self.root, "iscc-stub.cmd")
        with open(self.stub, "w", encoding="ascii") as f:
            f.write(f'@powershell -NoProfile -ExecutionPolicy Bypass -File "{stub_ps1}" %*\r\n@exit /b %ERRORLEVEL%\r\n')

    def tearDown(self):
        self.tmp.cleanup()

    def vst3_bundle(self, version=VERSION, cid=CID, binary_version=None):
        os.makedirs(os.path.join(self.vst3, "Contents", "Resources"), exist_ok=True)
        with open(os.path.join(self.vst3, "Contents", "Resources", "moduleinfo.json"), "w") as f:
            f.write(f'{{ "Version": "{version}", "Classes": [ {{ "CID": "{cid}" }} ] }}')
        dll = os.path.join(self.vst3, VST3_DLL)
        os.makedirs(os.path.dirname(dll), exist_ok=True)
        shutil.copyfile(self.dll[binary_version or version], dll)

    def run_script(self, mode="ok", *extra, signed="", build=None):
        env = dict(os.environ, STUB_MODE=mode, STUB_ARGS=self.args_file, STUB_SIGNED=signed)
        r = powershell("-File", SCRIPT, "-Version", VERSION, "-BuildDir", build or self.build,
                       "-OutDir", self.out, "-Iscc", self.stub, *extra, env=env)
        defines = {}
        if os.path.isfile(self.args_file):
            with open(self.args_file, encoding="utf-8-sig") as f:
                for line in f.read().splitlines():
                    m = re.match(r"^/D(\w+)=(.*)$", line)
                    if m:
                        defines[m.group(1)] = m.group(2)
        return r.returncode, r.stdout + r.stderr, defines


class BuildScript(Tree):
    def test_the_defines_and_the_setup(self):
        code, out, d = self.run_script("ok")
        self.assertEqual(code, 0, out)
        self.assertEqual(d["AppVersion"], VERSION)
        self.assertEqual(d["OutputName"], SETUP)
        self.assertEqual(os.path.normcase(d["Vst3Dir"]), os.path.normcase(self.vst3))
        self.assertTrue(os.path.isabs(d["OutDir"]))
        self.assertNotIn("AaxDir", d)
        self.assertNotIn("SignedUninstallerDir", d)
        self.assertTrue(os.path.isfile(os.path.join(self.out, SETUP + ".exe")))
        self.assertIn(f"Created {os.path.join(self.out, SETUP + '.exe')}", out)

    def manifest_seen(self, build=None):
        manifest = os.path.join(self.root, "seen-manifest.txt")
        # The stub copies the manifest before the script deletes its work folder.
        stub = STUB.replace('switch ($env:STUB_MODE)',
                            f'Copy-Item -LiteralPath (Value "Vst3Manifest") "{manifest}"\nswitch ($env:STUB_MODE)')
        with open(os.path.join(self.root, "stub.ps1"), "w", encoding="utf-8") as f:
            f.write(stub)
        code, out, _ = self.run_script("ok", build=build)
        self.assertEqual(code, 0, out)
        with open(manifest, encoding="ascii") as f:
            return f.read().splitlines()

    def test_the_manifest_lists_every_file_of_the_bundle(self):
        self.assertEqual(self.manifest_seen(), [r"Contents\Resources\moduleinfo.json", VST3_DLL])

    def test_the_manifest_is_the_same_from_a_short_8dot3_path(self):
        # A build folder given by its short name (CI's temp folder is C:\Users\RUNNER~1\...):
        # the bundle's files still list by their path inside it.
        import ctypes
        buf = ctypes.create_unicode_buffer(1024)
        ctypes.windll.kernel32.GetShortPathNameW(self.build, buf, len(buf))
        if not buf.value or buf.value.lower() == self.build.lower():
            self.skipTest("no 8.3 names on this volume")
        self.assertEqual(self.manifest_seen(build=buf.value), [r"Contents\Resources\moduleinfo.json", VST3_DLL])

    def test_a_relative_out_folder_is_made_absolute(self):
        env = dict(os.environ, STUB_MODE="ok", STUB_ARGS=self.args_file)
        r = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", SCRIPT,
                            "-Version", VERSION, "-BuildDir", self.build, "-OutDir", "rel-out", "-Iscc", self.stub],
                           capture_output=True, text=True, env=env, cwd=self.root)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(os.path.isfile(os.path.join(self.root, "rel-out", SETUP + ".exe")))

    def test_a_bundle_at_another_version_is_refused(self):
        self.vst3_bundle(version="2.0.1")
        code, out, d = self.run_script("ok")
        self.assertEqual(code, 1)
        self.assertIn("not 2.0.2", out)
        self.assertEqual(d, {}, "nothing is compiled")

    def test_a_binary_at_another_version_is_refused(self):
        self.vst3_bundle(binary_version="2.0.1")
        code, out, _ = self.run_script("ok")
        self.assertEqual(code, 1)
        self.assertIn("file version 2.0.1", out)

    def test_another_class_id_is_refused(self):
        self.vst3_bundle(cid="0" * 32)
        code, out, _ = self.run_script("ok")
        self.assertEqual(code, 1)
        self.assertIn("class ID", out)

    def test_no_bundle_is_refused(self):
        shutil.rmtree(self.vst3)
        code, out, _ = self.run_script("ok")
        self.assertEqual(code, 1)
        self.assertIn("Missing Biltroy Scope.vst3", out)

    def test_require_signed_needs_the_uninstaller_signed_too(self):
        code, out, d = self.run_script("ok", "-RequireSigned")
        self.assertEqual(code, 1)
        self.assertIn("-SignedUninstallerDir", out)
        self.assertEqual(d, {})

    def test_require_signed_refuses_an_unsigned_vst3(self):
        code, out, d = self.run_script("ok", "-RequireSigned", "-SignedUninstallerDir", os.path.join(self.root, "u"))
        self.assertEqual(code, 1)
        self.assertIn("the VST3's Authenticode signature is NotSigned", out)
        self.assertEqual(d, {})

    def test_the_aax_arguments_are_make_release_s(self):
        code, out, _ = self.run_script("ok", "-RequireAax")
        self.assertEqual(code, 1)
        self.assertIn("-RequireAax and no -Aax", out)
        code, out, _ = self.run_script("ok", "-Aax", "")
        self.assertEqual(code, 1)
        self.assertIn("-Aax is empty", out)
        aax = os.path.join(self.root, "Biltroy Scope.aaxplugin")
        versioned_dll(os.path.join(aax, AAX_DLL), VERSION)
        code, out, _ = self.run_script("ok", "-Aax", aax)
        self.assertEqual(code, 1)
        self.assertIn("the AAX's Authenticode signature is NotSigned", out)

    def test_a_compiler_failure_fails(self):
        code, out, _ = self.run_script("fail")
        self.assertEqual(code, 1)
        self.assertIn("ISCC failed", out)

    def test_a_compiler_that_makes_no_setup_fails(self):
        code, out, _ = self.run_script("nosetup")
        self.assertEqual(code, 1)
        self.assertIn("ISCC made no", out)


class SignedUninstaller(Tree):
    def unins(self):
        return os.path.join(self.root, "unins")

    def test_the_first_pass_stops_for_the_signature(self):
        code, out, d = self.run_script("wait", "-SignedUninstallerDir", self.unins())
        self.assertEqual(code, 8, out)
        self.assertEqual(os.path.normcase(d["SignedUninstallerDir"]), os.path.normcase(self.unins()))
        self.assertIn("Sign the uninstaller, then run this again", out)

    def test_the_second_pass_builds(self):
        code, out, d = self.run_script("ok", "-SignedUninstallerDir", self.unins())
        self.assertEqual(code, 0, out)
        self.assertIn("SignedUninstallerDir", d)

    def test_other_failures_stay_failures(self):
        for mode in ("fail", "two"):
            with self.subTest(mode=mode):
                code, out, _ = self.run_script(mode, "-SignedUninstallerDir", self.unins())
                self.assertEqual(code, 1, out)
                shutil.rmtree(self.unins(), ignore_errors=True)

    def test_a_signed_uninstaller_is_not_asked_for_again(self):
        # A program with an embedded signature under the uninstaller's name: the compiler
        # failed for another reason, which must not read as "sign it".
        signed = signed_program()
        if not signed:
            self.skipTest("no program with an embedded signature on this machine")
        code, out, _ = self.run_script("signed", "-SignedUninstallerDir", self.unins(), signed=signed)
        self.assertEqual(code, 1, out)
        self.assertIn("ISCC failed", out)


def signed_program():
    """A program with an embedded Authenticode signature on this machine (None = none found):
    python.org's python.exe, Git's or Node's. Windows' own programs are catalog-signed."""
    for c in (os.path.join(sys.base_prefix, "python.exe"),
              r"C:\Program Files\Git\cmd\git.exe", r"C:\Program Files\nodejs\node.exe"):
        if os.path.isfile(c) and powershell("-Command",
                f"[Security.Cryptography.X509Certificates.X509Certificate]::CreateFromSignedFile('{c}') | Out-Null").returncode == 0:
            return c
    return None


class Script(unittest.TestCase):
    """installer.iss, read for what it promises."""

    @classmethod
    def setUpClass(cls):
        with open(ISS, encoding="utf-8") as f:
            cls.iss = f.read()

    def setting(self, name):
        m = re.search(rf"^{name}=(.*)$", self.iss, re.M)
        return m.group(1).strip() if m else None

    def test_the_app_id_never_changes(self):
        self.assertEqual(self.setting("AppId"), "{{B8E1D2DE-47ED-48AE-9AA0-03BBAB143900}")

    def test_one_elevated_machine_wide_x64_setup(self):
        self.assertEqual(self.setting("PrivilegesRequired"), "admin")
        self.assertEqual(self.setting("ArchitecturesInstallIn64BitMode"), "x64compatible")
        self.assertEqual(self.setting("AppPublisher"), "Biltroy Audio LLC")
        self.assertEqual(self.setting("AppVersion"), "{#AppVersion}")
        self.assertEqual(self.setting("OutputBaseFilename"), "{#OutputName}")

    def test_the_bundles_go_to_the_hosts_folders(self):
        self.assertIn(r'DestDir: "{commoncf64}\VST3\Biltroy Scope.vst3"; Components: vst3', self.iss)
        self.assertIn(r'DestDir: "{commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin"; Components: aax', self.iss)

    def test_the_uninstall_removes_both_bundles(self):
        self.assertIn(r'Type: filesandordirs; Name: "{commoncf64}\VST3\Biltroy Scope.vst3"', self.iss)
        self.assertIn(r'Type: filesandordirs; Name: "{commoncf64}\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin"', self.iss)


# A held plugin refusing the install and the uninstall is behavior: installer_test.ps1
# proves it on a real install (the batch check and the Windows release run it).

IN_CI = os.environ.get("GITHUB_ACTIONS") == "true"


def elevated():
    import ctypes
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


@unittest.skipUnless(ON_WINDOWS, "Windows only")
class EndToEndScriptLoads(unittest.TestCase):
    """installer_test.ps1 up to its elevation check: every definition in it runs (its
    variables, functions and the loader it holds plugins with). Elevated, it would install
    for real, so this runs only without elevation; CI runs the whole script elevated."""

    def test_it_loads_with_every_switch_and_stops_for_elevation(self):
        if elevated():
            self.skipTest("elevated: the script would install for real")
        with tempfile.TemporaryDirectory() as d:
            setup = os.path.join(d, SETUP + ".exe")
            open(setup, "wb").close()
            r = powershell("-File", os.path.join(HERE, "installer_test.ps1"), "-Setup", setup, "-Aax", "-RequireSigned")
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("Run this from an elevated PowerShell", r.stdout)


@unittest.skipUnless(ON_WINDOWS and (find_iscc() or IN_CI), "Inno Setup is not installed")
class RealCompile(Tree):
    """installer.iss through the real ISCC, with dummy bundles; the setup is never run.
    In CI a missing Inno Setup fails rather than skips: the runner is meant to have it."""

    def setUp(self):
        super().setUp()
        self.assertTrue(find_iscc(), "Inno Setup is not installed on this CI runner")

    def compile(self, aax, extra=()):
        iscc = find_iscc()
        manifest = os.path.join(self.root, "vst3-manifest.txt")
        with open(manifest, "w", encoding="ascii") as f:
            f.write(VST3_DLL + "\n")
        defs = [f"/DAppVersion={VERSION}", f"/DOutputName={SETUP}", f"/DOutDir={self.out}",
                f"/DVst3Dir={self.vst3}", f"/DVst3Manifest={manifest}"]
        if aax:
            bundle = os.path.join(self.root, "Biltroy Scope.aaxplugin")
            versioned_dll(os.path.join(bundle, AAX_DLL), VERSION)
            defs += [f"/DAaxDir={bundle}", f"/DAaxManifest={manifest}"]
        return subprocess.run([iscc, "/Q", *defs, *extra, ISS], capture_output=True, text=True)

    def test_it_compiles_with_the_aax(self):
        r = self.compile(aax=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(os.path.isfile(os.path.join(self.out, SETUP + ".exe")))

    def test_it_compiles_without_the_aax(self):
        r = self.compile(aax=False)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_a_signed_uninstaller_folder_stops_for_the_signature(self):
        # The first of the release's two compiles: Inno Setup writes the uninstaller to sign
        # and fails, making no setup (make-installer.ps1 turns that into exit 8).
        unins = os.path.join(self.root, "uninstaller")
        os.makedirs(unins)
        r = self.compile(aax=False, extra=[f"/DSignedUninstallerDir={unins}"])
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(len([n for n in os.listdir(unins) if re.fullmatch(r"uninst-.+\.e32", n)]), 1, os.listdir(unins))
        self.assertFalse(os.path.isfile(os.path.join(self.out, SETUP + ".exe")))

    def test_a_missing_define_stops_it(self):
        r = subprocess.run([find_iscc(), "/Q", f"/DAppVersion={VERSION}", ISS], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("OutputName", r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
