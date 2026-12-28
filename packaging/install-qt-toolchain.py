#!/usr/bin/env python3
"""Install a pinned Qt kit from Qt's per-architecture online repository.

aqtinstall 3.3.0 cannot resolve the qt6_<version>_<variant> folders that Qt
6.11 moved to, so this script reads the repository's Updates.xml itself,
verifies every archive against its published checksum and extracts it to the
'Operation Extract' target directory (for example <output>/6.11.3/mingw_64).
Only the Python standard library and py7zr (already required by aqtinstall)
are used. Exit code is 1 on any failure.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import sys
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ElementTree

REPO_ROOT = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/"
# Documentation archives are not needed to build or package the application.
SKIP_ARCHIVE_PREFIXES = ("qtdoc",)
CHECKSUM_ALGORITHMS = ("sha256", "sha1")
RETRIES = 5
RETRY_DELAY_SECONDS = 3.0
TIMEOUT_SECONDS = 120


class InstallError(Exception):
    """A user-facing installation failure."""


def repo_directory(version: str, arch: str) -> tuple[str, str]:
    """Return (repository folder, package prefix) for a Qt version and arch.

    Qt 6.11 stores packages under qt6_6113/qt6_6113_mingw/.
    """
    parts = version.split(".")
    if len(parts) < 3 or not all(part.isdigit() for part in parts[:3]):
        raise InstallError(f"version must look like 6.11.3, got: {version!r}")
    if "_" not in arch:
        raise InstallError(f"architecture must look like win64_mingw, got: {arch!r}")
    major = parts[0]
    digits = "".join(parts[:3])
    variant = arch.split("_", 1)[1]
    parent = f"qt{major}_{digits}"
    return f"{parent}/{parent}_{variant}", f"qt.qt{major}.{digits}"


def repository_url(version: str, arch: str) -> str:
    folder, _ = repo_directory(version, arch)
    return f"{REPO_ROOT}{folder}/"


def fetch_bytes(url: str, retries: int = RETRIES) -> bytes:
    """Download a small resource, retrying network errors with a delay."""
    last_error: object | None = None
    for attempt in range(1, retries + 1):
        try:
            with urllib.request.urlopen(url, timeout=TIMEOUT_SECONDS) as response:
                return response.read()
        except urllib.error.HTTPError as exc:
            if exc.code == 404:
                raise
            last_error = exc
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_error = exc
        if attempt < retries:
            print(f"retrying {url} after error: {last_error}", flush=True)
            time.sleep(RETRY_DELAY_SECONDS * attempt)
    raise InstallError(f"failed to fetch {url}: {last_error}")


def remote_size(url: str) -> int | None:
    """Return the Content-Length of a resource when the server reports it."""
    request = urllib.request.Request(url, method="HEAD")
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
            length = response.headers.get("Content-Length")
            return int(length) if length and length.isdigit() else None
    except (urllib.error.URLError, TimeoutError, OSError, ValueError):
        return None


def fetch_checksum(url: str) -> tuple[str, str]:
    """Return (algorithm, expected hex digest) from the published checksum."""
    for algorithm in CHECKSUM_ALGORITHMS:
        checksum_url = f"{url}.{algorithm}"
        try:
            text = fetch_bytes(checksum_url).decode("utf-8", "replace")
        except urllib.error.HTTPError as exc:
            if exc.code == 404:
                continue
            raise InstallError(f"failed to fetch {checksum_url}: HTTP {exc.code}") from exc
        fields = text.split()
        if not fields:
            raise InstallError(f"empty checksum file: {checksum_url}")
        value = fields[0].lower()
        expected_length = hashlib.new(algorithm).digest_size * 2
        if len(value) != expected_length or any(c not in "0123456789abcdef" for c in value):
            raise InstallError(f"malformed {algorithm} checksum in {checksum_url}: {value!r}")
        return algorithm, value
    raise InstallError(f"no published {('/'.join(CHECKSUM_ALGORITHMS))} checksum for {url}")


def download_archive(url: str, destination: pathlib.Path) -> dict[str, str]:
    """Stream a large archive to disk, returning its sha256 and sha1 digests."""
    last_error: object | None = None
    for attempt in range(1, RETRIES + 1):
        digests = {"sha256": hashlib.sha256(), "sha1": hashlib.sha1()}
        try:
            with urllib.request.urlopen(url, timeout=TIMEOUT_SECONDS) as response:
                with destination.open("wb") as handle:
                    while True:
                        chunk = response.read(1 << 20)
                        if not chunk:
                            break
                        handle.write(chunk)
                        for hasher in digests.values():
                            hasher.update(chunk)
            return {name: hasher.hexdigest() for name, hasher in digests.items()}
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            last_error = exc
            destination.unlink(missing_ok=True)
            if attempt < RETRIES:
                print(f"retrying {url} after error: {exc}", flush=True)
                time.sleep(RETRY_DELAY_SECONDS * attempt)
    raise InstallError(f"failed to download {url}: {last_error}")


class Archive:
    """One downloadable archive and the directory it must be extracted to."""

    def __init__(self, package: str, package_version: str, name: str, url: str, target: str):
        self.package = package
        self.package_version = package_version
        self.name = name
        self.url = url
        self.target = target


def plan_archives(updates: ElementTree.Element, version: str, arch: str, modules: list[str],
                  output: pathlib.Path) -> tuple[list[Archive], list[Archive]]:
    """Read Updates.xml and return (archives to install, skipped archives)."""
    _, package_prefix = repo_directory(version, arch)
    packages = {node.findtext("Name"): node for node in updates.iter("PackageUpdate")}
    wanted = [f"{package_prefix}.{arch}"]
    wanted += [f"{package_prefix}.addons.{module}.{arch}" for module in modules]
    base_url = repository_url(version, arch)

    selected: list[Archive] = []
    skipped: list[Archive] = []
    for package_name in wanted:
        node = packages.get(package_name)
        if node is None:
            available = sorted(
                name for name in packages
                if name and ".addons." in name and name.endswith(f".{arch}")
                and ".debug_information" not in name)
            raise InstallError(
                f"package {package_name} is not in {base_url}Updates.xml; "
                f"available addons: {', '.join(available[:12]) or 'none'}")
        package_version = (node.findtext("Version") or "").strip()
        if not package_version:
            raise InstallError(f"package {package_name} has no Version in Updates.xml")
        extracts: dict[str, str] = {}
        for operation in node.iter("Operation"):
            if (operation.attrib.get("name") or "").lower() != "extract":
                continue
            arguments = [(argument.text or "").strip() for argument in operation.iter("Argument")]
            if len(arguments) < 2 or not arguments[0] or not arguments[1]:
                raise InstallError(f"package {package_name} has a malformed Extract operation")
            extracts[arguments[1].lower()] = arguments[0]
        listed = [name.strip() for name in (node.findtext("DownloadableArchives") or "").split(",")]
        for name in listed:
            if not name:
                continue
            url = f"{base_url}{package_name}/{package_version}{name}"
            if name.startswith(SKIP_ARCHIVE_PREFIXES):
                skipped.append(Archive(package_name, package_version, name, url, ""))
                continue
            target = extracts.get(name.lower())
            if target is None:
                raise InstallError(
                    f"package {package_name} lists archive {name} without an Operation Extract target")
            resolved = resolve_target(target, output)
            if not is_within(resolved, output):
                raise InstallError(
                    f"package {package_name} extracts outside the output folder: {target}")
            selected.append(Archive(package_name, package_version, name, url, target))
    if not selected:
        raise InstallError(f"no archives found for Qt {version} {arch} in {base_url}Updates.xml")
    return selected, skipped


def resolve_target(target: str, output: pathlib.Path) -> pathlib.Path:
    """Replace the @TargetDir@ placeholder and resolve against the output root."""
    if "@TargetDir@" not in target:
        raise InstallError(f"Extract target does not use @TargetDir@: {target}")
    relative = target.replace("@TargetDir@", "").strip("/\\")
    resolved = (output / relative).resolve() if relative else output.resolve()
    return resolved


def is_within(path: pathlib.Path, root: pathlib.Path) -> bool:
    """True when path stays inside root after resolving."""
    try:
        return os.path.commonpath([os.path.normcase(str(path)), os.path.normcase(str(root))]) == \
            os.path.normcase(str(root))
    except ValueError:
        return False


def validate_members(archive_path: pathlib.Path, destination: pathlib.Path,
                     output: pathlib.Path) -> None:
    """Refuse archives with absolute, drive-qualified or parent entries."""
    import py7zr  # Imported lazily so --list works without py7zr installed.

    try:
        with py7zr.SevenZipFile(archive_path, mode="r") as seven:
            names = seven.getnames()
    except Exception as exc:  # py7zr raises several unrelated exception types.
        raise InstallError(f"cannot read archive {archive_path.name}: {exc}") from exc
    for name in names:
        normalized = name.replace("\\", "/")
        segments = normalized.split("/")
        if normalized.startswith("/") or ":" in segments[0] or any(p == ".." for p in segments):
            raise InstallError(f"archive {archive_path.name} has an unsafe entry: {name}")
        entry = (destination / normalized).resolve()
        if not is_within(entry, output.resolve()):
            raise InstallError(
                f"archive {archive_path.name} entry would leave the output folder: {name}")


def extract_archive(archive_path: pathlib.Path, destination: pathlib.Path,
                    output: pathlib.Path) -> None:
    import py7zr

    destination.mkdir(parents=True, exist_ok=True)
    try:
        with py7zr.SevenZipFile(archive_path, mode="r") as seven:
            seven.extractall(path=destination)
    except Exception as exc:  # py7zr raises several unrelated exception types.
        raise InstallError(f"cannot extract {archive_path.name}: {exc}") from exc


def apply_kit_patches(kit_directory: pathlib.Path) -> None:
    """Write the qt.conf and qconfig.pri patches aqtinstall normally applies."""
    qt_conf = kit_directory / "bin" / "qt.conf"
    if qt_conf.exists():
        print(f"keeping existing {qt_conf.relative_to(kit_directory)}")
    else:
        qt_conf.parent.mkdir(parents=True, exist_ok=True)
        qt_conf.write_text("[Paths]\nPrefix=..\n", encoding="utf-8", newline="\n")
        print(f"wrote {qt_conf.relative_to(kit_directory)}")

    qconfig = kit_directory / "mkspecs" / "qconfig.pri"
    wanted_lines = {"QT_EDITION": "QT_EDITION = OpenSource", "QT_LICHECK": "QT_LICHECK ="}
    replaced = set()
    patched: list[str] = []
    for line in qconfig.read_text(encoding="utf-8").splitlines():
        key = line.split("=", 1)[0].strip()
        patched.append(wanted_lines.get(key, line))
        replaced.add(key)
    patched += [text for key, text in wanted_lines.items() if key not in replaced]
    qconfig.write_text("\n".join(patched) + "\n", encoding="utf-8", newline="\n")
    print(f"patched {qconfig.relative_to(kit_directory)}")


def format_size(size: int | None) -> str:
    if size is None:
        return "unknown size"
    value = float(size)
    for unit in ("B", "KiB", "MiB", "GiB"):
        if value < 1024 or unit == "GiB":
            return f"{value:.1f} {unit}" if unit != "B" else f"{int(value)} B"
        value /= 1024
    return f"{size} B"


def list_archives(archives: list[Archive], skipped: list[Archive], output: pathlib.Path) -> None:
    total = 0
    for archive in archives:
        algorithm, digest = fetch_checksum(archive.url)
        size = remote_size(archive.url)
        total += size or 0
        print(f"{archive.name}\n  package  {archive.package} {archive.package_version}\n"
              f"  target   {archive.target.replace('@TargetDir@', str(output))}\n"
              f"  size     {format_size(size)}\n"
              f"  checksum {algorithm} {digest}\n  url      {archive.url}.{algorithm}")
    for archive in skipped:
        print(f"{archive.name}\n  skipped  documentation archive")
    print(f"total: {len(archives)} archives, {format_size(total if total else None)}")


def install(archives: list[Archive], output: pathlib.Path) -> None:
    cache = output / ".install-cache"
    cache.mkdir(parents=True, exist_ok=True)
    kit_directories: list[pathlib.Path] = []
    try:
        for index, archive in enumerate(archives, start=1):
            print(f"[{index}/{len(archives)}] {archive.name}", flush=True)
            destination = resolve_target(archive.target, output)
            algorithm, expected = fetch_checksum(archive.url)
            archive_path = cache / archive.name
            digests = download_archive(archive.url, archive_path)
            actual = digests[algorithm]
            if actual != expected:
                archive_path.unlink(missing_ok=True)
                raise InstallError(
                    f"checksum mismatch for {archive.name}: expected {algorithm} {expected}, "
                    f"got {actual}")
            print(f"  verified {algorithm} {actual}", flush=True)
            validate_members(archive_path, destination, output)
            extract_archive(archive_path, destination, output)
            archive_path.unlink(missing_ok=True)
            if destination not in kit_directories:
                kit_directories.append(destination)
        # The MinGW runtime archive targets <kit>/bin, which is not a kit itself.
        kit_directories = [directory for directory in kit_directories
                           if (directory / "mkspecs" / "qconfig.pri").exists()]
        if not kit_directories:
            raise InstallError("the installed archives contain no Qt kit (mkspecs/qconfig.pri)")
        for kit_directory in kit_directories:
            apply_kit_patches(kit_directory)
    finally:
        for leftover in cache.glob("*"):
            leftover.unlink(missing_ok=True)
        if cache.exists() and not any(cache.iterdir()):
            cache.rmdir()
    for kit_directory in kit_directories:
        print(f"installed Qt kit: {kit_directory}")


def parse_arguments(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Download, verify and extract a pinned Qt kit from Qt's online repository.")
    parser.add_argument("--version", required=True, help="Qt version, for example 6.11.3")
    parser.add_argument("--arch", required=True, help="Qt architecture, for example win64_mingw")
    parser.add_argument("--modules", default="",
                        help="comma or space separated addon modules, for example qtmultimedia")
    parser.add_argument("--output", default="tools/Qt",
                        help="installation root that @TargetDir@ expands to (default: tools/Qt)")
    parser.add_argument("--list", action="store_true",
                        help="print archives, sizes and checksums without downloading them")
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    arguments = parse_arguments(argv)
    modules = [module.strip() for module in arguments.modules.replace(",", " ").split() if module.strip()]
    output = pathlib.Path(arguments.output).expanduser().resolve()
    base_url = repository_url(arguments.version, arguments.arch)
    try:
        updates_text = fetch_bytes(f"{base_url}Updates.xml")
    except urllib.error.HTTPError as exc:
        if exc.code == 404:
            raise InstallError(f"repository metadata not found: {base_url}Updates.xml") from exc
        raise InstallError(f"failed to fetch {base_url}Updates.xml: HTTP {exc.code}") from exc
    try:
        updates = ElementTree.fromstring(updates_text)
    except ElementTree.ParseError as exc:
        raise InstallError(f"invalid XML in {base_url}Updates.xml: {exc}") from exc
    archives, skipped = plan_archives(updates, arguments.version, arguments.arch, modules, output)
    if arguments.list:
        list_archives(archives, skipped, output)
        return 0
    install(archives, output)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except InstallError as error:
        print(f"error: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("error: interrupted", file=sys.stderr)
        sys.exit(1)
    except Exception as error:  # Keep CI failures short and explicit.
        print(f"error: unexpected {type(error).__name__}: {error}", file=sys.stderr)
        sys.exit(1)
