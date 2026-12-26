import contextlib
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
import xml.etree.ElementTree as ET
from collections.abc import Mapping
from pathlib import Path
from unittest.mock import patch

from ci.internal.check_tests import check
from ci.tools import main as ci


def layer(name: str, kind: bytes = tarfile.REGTYPE, contents: bytes = b"") -> bytes:
    stream = io.BytesIO()
    with tarfile.open(fileobj=stream, mode="w") as archive:
        entry = tarfile.TarInfo(f"etc/pacman.d/gnupg/{name}")
        entry.type = kind
        entry.size = len(contents)
        archive.addfile(entry, io.BytesIO(contents))
    return stream.getvalue()


class LocalCI(unittest.TestCase):
    def __init__(self, methodName: str = "runTest") -> None:
        super().__init__(methodName)
        self.system: str = "Linux"
        self.machine: str = "x86_64"
        self.failure: str | None = None
        self.layers: list[bytes] = [
            layer("private-keys-v1.d", tarfile.DIRTYPE),
            layer("secring.gpg"),
        ]
        self.metadata: Mapping[str, object] = {}
        self.calls: list[list[str]] = []
        self.output: io.StringIO = io.StringIO()

    def podman(
        self, argv: list[str], **kwargs: object
    ) -> subprocess.CompletedProcess[str]:
        self.assertEqual(argv[:2], ["podman", "--remote=false"])
        self.assertEqual(kwargs["cwd"], ci.ROOT)
        self.assertTrue(kwargs["check"])
        cmd, *args = argv[2:]
        self.calls.append(argv[2:])
        if cmd == self.failure:
            raise subprocess.CalledProcessError(42, argv)
        digests = [hashlib.sha256(data).hexdigest() for data in self.layers]
        if cmd == "save":
            self.assertEqual(args[-1], "a" * 64)
            blobs = Path(args[args.index("-o") + 1]) / "blobs/sha256"
            blobs.mkdir(parents=True)
            for digest, data in zip(digests, self.layers):
                _ = (blobs / digest).write_bytes(data)
        image = {
            "Id": "a" * 64,
            "Size": 123,
            "Os": "linux",
            "Architecture": "arm64" if self.machine == "aarch64" else "amd64",
            "RootFS": {"Layers": [f"sha256:{digest}" for digest in digests]},
            **self.metadata,
        }
        return subprocess.CompletedProcess(argv, 0, json.dumps([image]))

    def invoke(self, *args: str, status: int = 0) -> list[list[str]]:
        self.calls.clear()
        with (
            patch("platform.system", return_value=self.system),
            patch("platform.machine", return_value=self.machine),
            patch("subprocess.run", side_effect=self.podman),
            contextlib.redirect_stdout(self.output),
            contextlib.redirect_stderr(self.output),
        ):
            try:
                result = ci.main(args)
            except SystemExit as error:
                result = error.code
        self.assertEqual(result, status, (args, self.output.getvalue()[-500:]))
        runs: list[list[str]] = []
        for cmd, *options in self.calls:
            if cmd == "run":
                for flag in (
                    "--rm",
                    "--pull=never",
                    "--entrypoint=bash",
                    f"{ci.ROOT}:/workspace:ro",
                ):
                    self.assertIn(flag, options)
                runs.append(options[options.index("a" * 64) + 1 :])
            if "push" not in args:
                self.assertNotEqual(cmd, "push")
        return runs

    def test_usage(self):
        for flag in ("-h", "--help"):
            _ = self.invoke(flag)
            self.assertIn("usage:", self.output.getvalue())
        for args in (
            (),
            ("image",),
            ("image", "bad", "push"),
            ("image", "nix", "login"),
            ("image", "nix", "push", "extra"),
            ("native",),
            ("native", "gcc-debug", "--pin"),
            ("tidy", "--base", ""),
            ("all", "--base=-bad"),
            ("unknown",),
        ):
            with self.subTest(args=args):
                _ = self.invoke(*args, status=2)
                self.assertFalse(self.calls)
        _ = self.invoke("native", "missing", status=1)
        self.assertFalse(self.calls)

    def test_host_selection(self):
        for self.machine, args in (
            ("x86_64", ("image", "archlinuxarm", "push")),
            ("aarch64", ("image", "archlinux", "rebuild")),
            ("aarch64", ("image", "nix", "verify")),
            ("aarch64", ("tidy",)),
            ("aarch64", ("fuzz",)),
            ("aarch64", ("nix",)),
            ("other", ("all",)),
        ):
            _ = self.invoke(*args, status=1)
            self.assertFalse(self.calls)
        self.system = "Darwin"
        self.machine = "x86_64"
        _ = self.invoke("all", status=1)
        self.assertFalse(self.calls)

    def test_image_lifecycle(self):
        for target in ci.TARGETS:
            with (
                self.subTest(target=target),
                tempfile.TemporaryDirectory() as cwd,
                contextlib.chdir(cwd),
            ):
                arm = target == "archlinuxarm"
                self.machine = "aarch64" if arm else "x86_64"
                ref = ci.mapping(ci.workflow("ci")[target]["with"])["image"]
                _ = self.invoke("image", target, "rebuild")
                flags = ["--platform", "linux/arm64"] if arm else []
                self.assertEqual(
                    self.calls,
                    [
                        [
                            "build",
                            *flags,
                            "--pull=always",
                            "--no-cache",
                            "-t",
                            ref,
                            "-f",
                            f"ci/{target}/Containerfile",
                            ".",
                        ]
                    ],
                )
                runs = self.invoke("image", target, "verify")
                self.assertEqual(self.calls[0], ["image", "inspect", ref])
                if target == "nix":
                    self.assertEqual(runs, [["ci/internal/nix.sh"]])
                    self.assertIn("--network=none", self.calls[-1])
                else:
                    self.assertEqual(len(runs), 5)
                    self.assertEqual(
                        runs,
                        [
                            ["ci/internal/build.sh", name, *config, "pinned"]
                            for name, config in ci.native_matrix().items()
                        ],
                    )
                _ = self.invoke("image", target, "push")
                self.assertEqual(
                    [c[0] for c in self.calls],
                    ["image", "push"] if target == "nix" else ["image", "save", "push"],
                )
                self.assertEqual(
                    self.calls[-1],
                    [
                        "push",
                        "--compression-format=zstd",
                        "--compression-level=20",
                        "a" * 64,
                        f"docker://{ref}",
                    ],
                )

    def test_individual_and_full_checks(self):
        for self.machine in ("x86_64", "aarch64"):
            self.assertEqual(
                self.invoke("native", "gcc-debug")[0][1:],
                ["gcc-debug", "debug", "gcc", "g++", "offline"],
            )
            self.assertEqual(
                self.invoke("native", "clang-asan-ubsan", "--pinned")[0][1:],
                ["clang-asan-ubsan", "asan", "clang", "clang++", "pinned"],
            )
            runs = self.invoke("all")
            self.assertEqual(len(runs), 8 if self.machine == "x86_64" else 5)
            self.assertTrue(all(run[-1] == "pinned" for run in runs[:5]))
            self.assertIn(f"ARCHITECTURE={self.machine}", self.calls[1])
        self.machine = "x86_64"
        self.assertEqual(
            self.invoke("tidy", "--base", "HEAD~1"), [["ci/internal/tidy.sh", "HEAD~1"]]
        )
        self.assertEqual(self.invoke("fuzz"), [["ci/internal/build.sh", "fuzz"]])
        self.assertEqual(self.invoke("nix"), [["ci/internal/nix.sh"]])
        self.assertIn("--network=none", self.calls[-1])

    def test_failures_stop_immediately(self):
        for target in ci.TARGETS:
            self.machine = "aarch64" if target == "archlinuxarm" else "x86_64"
            for self.failure, action in (
                ("image", "verify"),
                ("image", "push"),
                ("build", "rebuild"),
                ("run", "verify"),
                ("push", "push"),
            ):
                _ = self.invoke("image", target, action, status=42)
                self.assertEqual(self.calls[-1][0], self.failure)
        self.machine = "aarch64"
        self.failure = "save"
        _ = self.invoke("image", "archlinuxarm", "push", status=42)
        self.assertEqual(self.calls[-1][0], "save")
        self.failure = "run"
        self.machine = "x86_64"
        for args in (("native", "gcc-debug"), ("all",), ("fuzz",), ("nix",), ("tidy",)):
            _ = self.invoke(*args, status=42)
            self.assertEqual(len(self.calls), 2)

    def test_invalid_image_metadata(self):
        for self.metadata in (
            {"Id": "bad"},
            {"Id": None},
            {"RootFS": None},
            {"RootFS": {"Layers": "not a list"}},
            {"Os": "darwin"},
            {"Architecture": "arm64"},
            {"Size": -1},
        ):
            for action in ("verify", "push"):
                _ = self.invoke("image", "archlinux", action, status=1)
                self.assertEqual(len(self.calls), 1)

    def test_corrupt_layer_blocks_publication(self):
        def corrupt(path: Path, _data: bytes) -> int:
            return path.write_text("corrupt")

        with patch.object(Path, "write_bytes", corrupt):
            _ = self.invoke("image", "archlinux", "push", status=1)
        self.assertIn("digest mismatch", self.output.getvalue())
        self.assertEqual(self.calls[-1][0], "save")

    def test_layer_rejection(self):
        self.machine = "aarch64"
        for self.layers in (
            [],
            [b"invalid"],
            [layer("private-keys-v1.d", tarfile.SYMTYPE)],
            [layer("private-keys-v1.d/key"), layer(".wh.private-keys-v1.d")],
            [layer("openpgp-revocs.d/revoke")],
            [layer("secring.gpg", contents=b"secret-data")],
        ):
            for action in ("verify", "push"):
                _ = self.invoke("image", "archlinuxarm", action, status=1)
                self.assertNotIn("secret-data", self.output.getvalue())
                self.assertFalse(any(c[0] in ("run", "push") for c in self.calls))

    def test_hosted_matrix_and_cache_owner(self):
        jobs = ci.workflow("ci")
        self.assertEqual(list(jobs), ["archlinux", "archlinuxarm", "nix", "quality"])
        counts: dict[str, int] = {}
        for name, caller in jobs.items():
            children = ci.workflow(Path(ci.text(caller["uses"])).stem)
            counts[name] = sum(
                len(ci.nonempty_list(ci.mapping(job, "strategy", "matrix")["include"]))
                if "strategy" in job
                else 1
                for job in children.values()
            )
        self.assertEqual(list(counts.values()), [5, 5, 1, 2])
        owners = [
            name
            for name, caller in jobs.items()
            if ci.mapping(caller["with"]).get("save-model-cache")
        ]
        self.assertEqual(owners, ["archlinux"])
        self.assertEqual(
            ci.mapping(jobs["quality"]["with"])["image"],
            ci.mapping(jobs["archlinux"]["with"])["image"],
        )

    def test_workflow_rejections(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / ".github/workflows"
            path.mkdir(parents=True)
            for name in ("ci.yml", "ci-native.yml"):
                _ = (path / name).write_bytes(
                    (ci.ROOT / ".github/workflows" / name).read_bytes()
                )
            caller = path / "ci.yml"
            matrix = path / "ci-native.yml"
            source = caller.read_text()
            ref = ci.text(ci.mapping(ci.workflow("ci")["nix"]["with"])["image"])
            rows = matrix.read_text()
            with patch.object(ci, "ROOT", root):
                for before, after in (
                    ("image: &arch-image", "other: &arch-image"),
                    ("image: &arch-image", "image: wrong\n      image: &arch-image"),
                    ("ghcr.io", "other.example"),
                    ("ci-archlinux:", "ci-nix:"),
                    (":latest", ":"),
                    (":latest", ":${{ ref }}"),
                    ("x86_64", "wrong"),
                    ("jobs:", "jobs: ["),
                    ("jobs:", "jobs: {}\njobs:"),
                    ("jobs:", "jobs:\n  unexpected: []"),
                ):
                    _ = caller.write_text(source.replace(before, after))
                    _ = self.invoke("image", "archlinux", "push", status=1)
                    self.assertFalse(self.calls)

                _ = caller.write_text(
                    source.replace(ref, ref.split(":")[0] + ":latest")
                )
                _ = self.invoke("image", "nix", "push", status=1)
                self.assertFalse(self.calls)
                _ = caller.write_text(source)
                for before, after in (
                    ("preset: asan", "preset: debug"),
                    ("gcc-release", "gcc-debug"),
                    ("preset: asan", "preset: ../asan"),
                    ("cc: gcc", "cc: false"),
                    ("cc: gcc", "cc: invalid name"),
                    ("include:", "exclude:"),
                    ("include:", "include:\n          - null"),
                ):
                    _ = matrix.write_text(rows.replace(before, after))
                    _ = self.invoke("image", "archlinux", "verify", status=1)
                    self.assertFalse(self.calls)


class BytecodeCache(unittest.TestCase):
    def test_discovery_from_outside_checkout(self):
        for prefix, disabled in ((None, False), ("custom", False), (None, True)):
            with (
                self.subTest(prefix=prefix, disabled=disabled),
                tempfile.TemporaryDirectory() as tmp,
            ):
                root = Path(tmp) / "repo"
                tests = root / "ci/tools/tests"
                tests.mkdir(parents=True)
                script = shutil.copyfile(ci.__file__, tests.parent / "main.py")
                _ = (tests / "test_probe.py").write_text(
                    "import unittest\nclass Probe(unittest.TestCase):\n    def test_ok(self): pass\n"
                )
                env = os.environ.copy()
                _ = env.pop("PYTHONPYCACHEPREFIX", None)
                _ = env.pop("PYTHONDONTWRITEBYTECODE", None)
                if prefix:
                    env["PYTHONPYCACHEPREFIX"] = prefix
                if disabled:
                    env["PYTHONDONTWRITEBYTECODE"] = "1"
                _ = subprocess.run(
                    [sys.executable, script, "test"],
                    cwd=tmp,
                    env=env,
                    check=True,
                    capture_output=True,
                )
                cache = Path(tmp) / prefix if prefix else root / ".cache/pycache"
                self.assertEqual(any(cache.rglob("test_probe.*.pyc")), not disabled)
                self.assertFalse(any(root.rglob("__pycache__")))


class TestResults(unittest.TestCase):
    def test_completeness_and_inference(self):
        suite = ET.fromstring(
            '<testsuite tests="1" skipped="0" failures="0"><testcase name="native-face-model"><system-out/></testcase></testsuite>'
        )
        check(suite, False)
        with self.assertRaises(ValueError):
            check(suite, True)
        output = suite.find("testcase/system-out")
        assert output is not None
        output.text = "Pinned ONNX inference passed\n"
        check(suite, True)
        for key in ("tests", "skipped", "disabled", "failures", "errors"):
            with (
                self.subTest(key=key),
                self.assertRaises(ValueError),
                patch.dict(suite.attrib, {key: "0" if key == "tests" else "1"}),
            ):
                check(suite, True)
