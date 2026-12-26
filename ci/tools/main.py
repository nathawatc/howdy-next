#!/usr/bin/env python3
"""Run local CI and maintain its native Podman images."""

import argparse
import hashlib
import json
import platform
import re
import subprocess
import sys
import tarfile
import tempfile
from collections.abc import Hashable, Sequence
from pathlib import Path
from typing import cast

ROOT = Path(__file__).resolve().parents[2]
if (
    __name__ == "__main__"
    and sys.pycache_prefix is None
    and not sys.dont_write_bytecode
):
    sys.pycache_prefix = str(ROOT / ".cache" / "pycache")

try:
    import yaml
    from yaml.constructor import BaseConstructor
    from yaml.nodes import MappingNode
except ModuleNotFoundError:
    sys.exit(
        "Local CI requires PyYAML. Install it for the Python interpreter running this CLI."
    )

PLATFORMS = {"x86_64": ("archlinux", "amd64"), "aarch64": ("archlinuxarm", "arm64")}
TARGETS = [target for target, _ in PLATFORMS.values()] + ["nix"]


class WorkflowLoader(yaml.SafeLoader):
    def unique_mapping(self, node: MappingNode) -> dict[Hashable, object]:
        # Use the base constructor so YAML merges cannot hide duplicate keys.
        result = BaseConstructor.construct_mapping(self, node)
        if len(result) != len(cast(Sequence[object], node.value)):
            raise ValueError("Duplicate workflow key")
        return result


WorkflowLoader.add_constructor("tag:yaml.org,2002:map", WorkflowLoader.unique_mapping)


def mapping(value: object, *keys: str) -> dict[str, object]:
    if not isinstance(value, dict):
        raise TypeError("Expected a mapping")
    data = cast(dict[str, object], value)
    for key in keys:
        data = mapping(data[key])
    return data


def nonempty_list(value: object) -> list[object]:
    if not isinstance(value, list) or not value:
        raise ValueError("Expected a nonempty list")
    return cast(list[object], value)


def text(value: object) -> str:
    if not isinstance(value, str):
        raise TypeError("Expected a string")
    return value


def workflow(name: str) -> dict[str, dict[str, object]]:
    path = ROOT / ".github/workflows" / f"{name}.yml"
    with path.open(encoding="utf-8") as stream:
        jobs = mapping(cast(object, yaml.load(stream, Loader=WorkflowLoader)), "jobs")
    return {name: mapping(job) for name, job in jobs.items()}


def native_matrix() -> dict[str, tuple[str, str, str]]:
    rows = mapping(workflow("ci-native")["native"], "strategy", "matrix")["include"]
    matrix: dict[str, tuple[str, str, str]] = {}
    for entry in nonempty_list(rows):
        row = mapping(entry)
        name = text(row["id"])
        args = text(row["preset"]), text(row["cc"]), text(row["cxx"])
        if (
            not text(row["name"]).strip()
            or not re.fullmatch(r"[a-z0-9][a-z0-9-]*", name)
            or not all(re.fullmatch(r"[a-z][a-z0-9+.-]*", arg) for arg in args)
            or "fuzz" in (name, args[0])
            or name in matrix
            or args in matrix.values()
        ):
            raise ValueError(f"Duplicate or invalid native configuration: {name}")
        matrix[name] = args
    return matrix


def image_ref(jobs: dict[str, dict[str, object]], target: str, machine: str) -> str:
    config = mapping(jobs[target]["with"])
    tag = r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}"
    if target == "nix":
        tag = r"[0-9]+\.[0-9]+\.[0-9]+-[0-9]+"
    elif config["architecture"] != machine or config["distribution"] != "arch":
        raise ValueError(f"Unexpected platform for {target}")
    ref = config["image"]
    if not isinstance(ref, str) or not re.fullmatch(
        rf"ghcr\.io/nathawatc/howdy-next/ci-{target}:{tag}", ref
    ):
        raise ValueError(f"Invalid image for {target} in ci.yml")
    return ref


def podman(*args: str, capture: bool = False) -> str | None:
    return subprocess.run(
        ["podman", "--remote=false", *args],
        cwd=ROOT,
        check=True,
        text=True,
        stdout=subprocess.PIPE if capture else None,
    ).stdout


def check_layers(image_id: str, layers: list[object]) -> None:
    # Inspect the actual ancestry, not a fresh resolution of the rolling tag or a merged rootfs.
    private_dirs = {"private-keys-v1.d", "openpgp-revocs.d"}
    with tempfile.TemporaryDirectory() as directory:
        _ = podman(
            "save",
            "--quiet",
            "--format=oci-dir",
            "--uncompressed",
            "-o",
            directory,
            image_id,
        )
        for layer in layers:
            if not isinstance(layer, str) or not re.fullmatch(
                r"sha256:[0-9a-f]{64}", layer
            ):
                raise ValueError("Invalid layer digest")
            digest = layer.removeprefix("sha256:")
            blob = Path(directory) / "blobs/sha256" / digest
            with blob.open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                    raise ValueError("Image layer digest mismatch")
            with tarfile.open(blob, "r:") as archive:
                for entry in archive:
                    path = Path(entry.name)
                    if (
                        private_dirs.intersection(path.parts[:-1])
                        or (path.name in private_dirs and not entry.isdir())
                        or (
                            path.name == "secring.gpg"
                            and (not entry.isfile() or entry.size)
                        )
                    ):
                        raise ValueError(f"Unsafe signing material in layer {layer}")
            print(f"Checked layer {layer}", flush=True)


def inspect_image(ref: str, arch: str, audit: bool = False) -> str:
    output = podman("image", "inspect", ref, capture=True)
    (entry,) = nonempty_list(cast(object, json.loads(text(output))))
    image = mapping(entry)
    image_id, size = text(image["Id"]), image["Size"]
    if (
        image["Os"] != "linux"
        or image["Architecture"] != arch
        or not re.fullmatch(r"[0-9a-f]{64}", image_id)
        or type(size) is not int
        or size <= 0
    ):
        raise ValueError(f"Expected a local linux/{arch} image for {ref}")
    print(f"{ref} {image_id} linux/{arch} ({size} bytes)", flush=True)
    if audit:
        check_layers(image_id, nonempty_list(mapping(image["RootFS"])["Layers"]))
    return image_id


def run(image_id: str, script: str, *args: str) -> None:
    options = ["-v", f"{ROOT}:/workspace:ro", "-w", "/workspace"]
    if script == "nix":
        options.append("--network=none")
    else:
        options += [
            "--mount",
            "type=tmpfs,destination=/workspace/build,tmpfs-mode=0755,notmpcopyup",
        ]
        if script == "build":
            for path in ("ccache", "ci-home", "ci-artifacts"):
                mode = "0700" if path == "ci-home" else "0755"
                options += [
                    "--mount",
                    f"type=tmpfs,destination=/tmp/{path},tmpfs-mode={mode}",
                ]
            options += [
                "-e",
                f"ARCHITECTURE={platform.machine()}",
                "-e",
                "DISTRIBUTION=arch",
            ]
    _ = podman(
        "run",
        "--rm",
        "--pull=never",
        "--entrypoint=bash",
        *options,
        image_id,
        f"ci/internal/{script}.sh",
        *args,
    )


class Arguments(argparse.Namespace):
    command: str = ""
    action: str | None = None
    target: str | None = None
    base: str | None = None
    configuration: str = ""
    pinned: bool = True


def arguments(argv: Sequence[str] | None) -> Arguments:
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="Requires Python 3.11+ and PyYAML. Container commands require Linux and local Podman.",
    )

    commands = parser.add_subparsers(dest="command", required=True)
    _ = commands.add_parser("test", help="discover and run CLI tests without Podman")
    image = commands.add_parser(
        "image",
        help="rebuild, verify or explicitly push a CI image",
        description=(
            "Maintainers: rebuild fresh, verify, then authenticate separately before push. "
            "Reverify if the tag changes. Arch verification checks layers and runs the pinned matrix."
        ),
    )
    _ = image.add_argument("target", choices=TARGETS)
    _ = image.add_argument("action", choices=("rebuild", "verify", "push"))
    native = commands.add_parser(
        "native", allow_abbrev=False, help="one native matrix ID (offline by default)"
    )
    _ = native.add_argument(
        "configuration", help="ci-native.yml matrix ID, e.g. gcc-debug"
    )
    _ = native.add_argument(
        "--pinned",
        action="store_true",
        default=False,
        help="download, verify and run pinned ONNX models",
    )
    _ = commands.add_parser(
        "fuzz", help="fixed-input replay and bounded libFuzzer runs (x86_64)"
    )
    commands.add_parser(
        "nix", help="offline flake and package checks (x86_64)"
    ).set_defaults(target="nix")
    for name, help_text in (
        ("tidy", "incremental clang-tidy (x86_64)"),
        ("all", "pinned native matrix, plus tidy, fuzz and Nix on x86_64"),
    ):
        command = commands.add_parser(name, help=help_text, allow_abbrev=False)
        _ = command.add_argument(
            "--base",
            help="tidy comparison commit (default: origin/main merge base or HEAD~1)",
        )
    args = parser.parse_args(argv, namespace=Arguments())
    if args.base is not None and not re.fullmatch(r"[^\s-][^\s]*", args.base):
        parser.error("expected a nonempty Git revision")
    return args


def execute(args: Arguments) -> None:
    machine = platform.machine()
    if platform.system() != "Linux" or machine not in PLATFORMS:
        raise ValueError(
            f"Unsupported host: expected native x86_64 or AArch64 Linux, got {machine}"
        )
    native, arch = PLATFORMS[machine]
    command = args.action or args.command
    target = args.target or native
    x86 = machine == "x86_64"
    if target not in (native, "nix") or (
        not x86 and (target == "nix" or command in ("tidy", "fuzz") or args.base)
    ):
        raise ValueError(
            f"Unsupported target or check on {machine}: {target} {command}"
        )
    jobs = workflow("ci")
    ref = image_ref(jobs, target, machine)
    if command == "rebuild":
        flags = ["--platform", "linux/arm64"] if arch == "arm64" else []
        _ = podman(
            "build",
            *flags,
            "--pull=always",
            "--no-cache",
            "-t",
            ref,
            "-f",
            f"ci/{target}/Containerfile",
            ".",
        )
        return
    matrix: dict[str, tuple[str, str, str]] = {}
    if target != "nix" and command in ("native", "all", "verify"):
        matrix = native_matrix()
        if command == "native":
            if args.configuration not in matrix:
                raise ValueError(f"Expected a configuration from: {', '.join(matrix)}")
            matrix = {args.configuration: matrix[args.configuration]}
    image_id = inspect_image(
        ref, arch, audit=args.command == "image" and target != "nix"
    )
    if command == "push":
        _ = podman(
            "push",
            "--compression-format=zstd",
            "--compression-level=20",
            image_id,
            f"docker://{ref}",
        )
        return
    if target == "nix":
        run(image_id, "nix")
        return
    for name, config in matrix.items():
        run(image_id, "build", name, *config, "pinned" if args.pinned else "offline")
    if not x86:
        return
    if command in ("tidy", "all"):
        run(image_id, "tidy", args.base or "")
    if command in ("fuzz", "all"):
        run(image_id, "build", "fuzz")
    if command == "all":
        run(inspect_image(image_ref(jobs, "nix", machine), arch), "nix")


def main(argv: Sequence[str] | None = None) -> int:
    try:
        args = arguments(argv)
        if args.command == "test":
            import unittest

            sys.path.insert(0, str(ROOT))
            suite = unittest.defaultTestLoader.discover(str(ROOT / "ci/tools/tests"))
            result = unittest.TextTestRunner().run(suite)
            return 0 if result.testsRun and result.wasSuccessful() else 1
        execute(args)
    except subprocess.CalledProcessError as error:
        return error.returncode
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        yaml.YAMLError,
        tarfile.TarError,
    ) as error:
        print(f"CI error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
