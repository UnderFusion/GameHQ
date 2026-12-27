"""Validate the request example in ADR 0001 and ratchet module boundaries.

Two views of the same include graph are checked. `module()` splits a few
headers into their own sub-modules and the resulting graph must stay acyclic.
`folder()` merges those sub-modules back into the top-level `src/` folders and
reports the cycles the splits hide; those are recorded in
`KNOWN_FOLDER_CYCLES` with the reason each one is accepted, and any cycle that
is not on that list fails the run.
"""

import json
from pathlib import Path
import re
import sys
import unittest


MAX_FRAME_BYTES = 4096
ID = re.compile(r"[a-zA-Z0-9._-]{1,64}")
FIELDS = {"v", "id", "method", "target"}
METHODS = {"media.read", "media.play", "capture.read"}


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate object member")
        result[key] = value
    return result


def parse_request(frame):
    if len(frame) > MAX_FRAME_BYTES:
        raise ValueError("Frame exceeds byte limit")
    try:
        request = json.loads(frame.decode("utf-8"), object_pairs_hook=unique_object)
    except RecursionError as error:
        raise ValueError("Frame nesting exceeds parser limits") from error
    if not isinstance(request, dict) or request.keys() != FIELDS:
        raise ValueError("Unexpected request fields")
    if type(request["v"]) is not int or request["v"] != 1:
        raise ValueError("Unsupported version")
    for field in ("id", "target"):
        if not isinstance(request[field], str) or not ID.fullmatch(request[field]):
            raise ValueError("Invalid request or resource identifier")
    if not isinstance(request["method"], str) or request["method"] not in METHODS:
        raise ValueError("Unsupported method")
    return request


class ModuleContractTest(unittest.TestCase):
    sample = b'{"v":1,"id":"r-12","method":"media.play","target":"session-7"}'

    def test_documented_shape(self):
        self.assertEqual(parse_request(self.sample)["target"], "session-7")

    def test_unknown_and_missing_fields(self):
        for frame in (
            self.sample[:-1] + b',"granted":true}',
            b'{"v":1,"id":"r","method":"media.play"}',
        ):
            with self.subTest(frame=frame), self.assertRaises(ValueError):
                parse_request(frame)

    def test_oversized_frame_and_identifier(self):
        with self.assertRaises(ValueError):
            parse_request(self.sample.ljust(MAX_FRAME_BYTES + 1))
        with self.assertRaises(ValueError):
            parse_request(self.sample.replace(b"r-12", b"r" * 65))

    def test_version_and_method_restrictions(self):
        for frame in (
            self.sample.replace(b'"v":1', b'"v":true'),
            self.sample.replace(b'"v":1', b'"v":2'),
            self.sample.replace(b'"media.play"', b'["media.play"]'),
            self.sample.replace(b"media.play", b"capture.delete"),
        ):
            with self.subTest(frame=frame), self.assertRaises(ValueError):
                parse_request(frame)

    def test_duplicate_and_malformed_members(self):
        for frame in (
            self.sample[:-1] + b',"target":"other"}',
            self.sample.replace(b"session-7", b"../example"),
            self.sample.replace(b"session-7", b"media\xff"),
        ):
            with self.subTest(frame=frame), self.assertRaises(ValueError):
                parse_request(frame)


SRC = Path(__file__).resolve().parents[2] / "src"
INCLUDE = re.compile(r'^\s*#\s*include\s*["<]([^">]+)[">]', re.MULTILINE)


def module(path):
    family, _, _ = path.partition("/")
    if path in {
        "input/BindingPattern.cpp", "input/BindingPattern.h",
        "input/ControlId.cpp", "input/ControlId.h",
    }:
        return "input-values"
    if path == "localization/NativeText.h":
        return "native-text"
    if path in {"input/InputDiagnostics.cpp", "input/InputDiagnostics.h"}:
        return "input-observability"
    if path in {"share/ShareTypes.cpp", "share/ShareTypes.h"}:
        return "share-values"
    if path in {"security/ShareSecurity.cpp", "security/ShareSecurity.h"}:
        return "share-credentials"
    return family


def folder(path):
    """Top-level src folder a file belongs to, ignoring the sub-module splits."""
    return path.partition("/")[0]


def source_includes(root):
    pairs = set()
    files = {path.relative_to(root).as_posix(): path for path in root.rglob("*")
             if path.suffix in {".h", ".hpp", ".cpp"} and path.is_file()}
    for name, path in files.items():
        for header in INCLUDE.findall(path.read_text(encoding="utf-8-sig")):
            relative = (path.parent / header).resolve()
            local = relative.relative_to(root).as_posix() if relative.is_relative_to(root) else ""
            resolved = local if local in files else header
            if resolved in files and module(name) != module(resolved):
                pairs.add((name, resolved))
    return pairs


def cyclic_includes(pairs):
    graph = {}
    for source, target in pairs:
        graph.setdefault(module(source), set()).add(module(target))

    def reachable(start):
        reached, pending = set(), [start]
        while pending:
            node = pending.pop()
            if node not in reached:
                reached.add(node)
                pending.extend(graph.get(node, ()))
        return reached

    closure = {node: reachable(node) for node in graph}
    return {(source, target) for source, target in pairs
            if module(source) in closure.get(module(target), ())}


def folder_cycles(pairs):
    """Elementary include cycles between top-level src folders.

    The sub-module splits in `module()` keep the module graph acyclic while the
    merged folder graph still cycles, for example `input/BindingEditorModel.h`
    including `storage/CaptureDatabase.h` while
    `storage/CaptureDatabase_Bindings.cpp` includes `input/`. Every elementary
    cycle is returned rotated to start at its alphabetically smallest folder.
    """
    graph = {}
    for source, target in pairs:
        start, end = folder(source), folder(target)
        if start != end:
            graph.setdefault(start, set()).add(end)
    cycles = set()

    def walk(start, path):
        for node in sorted(graph.get(path[-1], ())):
            if node == start:
                cycles.add(tuple(path))
            elif node not in path:
                walk(start, path + [node])

    for start in sorted(graph):
        walk(start, [start])
    return {min(cycle[index:] + cycle[:index] for index in range(len(cycle)))
            for cycle in cycles}


# Folder cycles the sub-module splits already keep out of the module graph.
# Each entry lists why the cycle is accepted; a cycle missing from this table
# fails the test, and an entry that no longer cycles must be deleted.
KNOWN_FOLDER_CYCLES = {
    ("config", "localization"):
        "localization/NativeText.h is the split-out native-text module, while "
        "localization/LanguagePreference.cpp reads config/ConfigKeys.h.",
    ("gameinput", "input"):
        "input/InputDiagnostics.h and input/ControlId.h are the split-out "
        "input-observability and input-values modules, while "
        "input/GameInputRouter.cpp includes gameinput/IGameInputApi.h.",
    ("input", "storage"):
        "input/BindingEditorModel_* include storage/CaptureDatabase.h and "
        "storage/CaptureDatabase_Bindings.cpp together with _MappingPresetRows.cpp "
        "include input headers; the editor and its persistence are one feature.",
    ("security", "share"):
        "share/ShareTypes.h is the split-out share-values module and "
        "security/ShareSecurity.h the split-out share-credentials module.",
    ("config", "security", "share"):
        "config/PortableProfileImporter.cpp checks security/ReleaseTrust.h and "
        "share/ reuses the same trust and credential helpers.",
    ("security", "share", "telegram"):
        "share/TelegramWiring.cpp drives telegram/ and "
        "telegram/TelegramAccount.h keeps its credential fields in "
        "security/ShareSecurity.h.",
    ("config", "security", "share", "localization"):
        "share/ text helpers read localization/ while localization/ reads "
        "config/ keys, closing the loop through the share and trust helpers.",
}


class ProductionDependencyTest(unittest.TestCase):
    def test_cyclic_includes_detects_transitive_cycle(self):
        chain = {("a/A.cpp", "b/B.h"), ("b/B.cpp", "c/C.h")}
        self.assertEqual(cyclic_includes(chain), set())
        loop = chain | {("c/C.cpp", "a/A.h")}
        self.assertEqual(cyclic_includes(loop), loop)

    def test_background_modules_do_not_import_ui_or_bootstrap(self):
        def forbidden(pairs):
            return sorted((a, b) for a, b in pairs
                          if module(a) in {"input", "capture", "storage", "core", "gameinput"}
                          and module(b) in {"ui", "app"})

        example = ("capture/Recorder.cpp", "ui/Window.h")
        self.assertEqual(forbidden([example]), [example])
        self.assertEqual(forbidden(source_includes(SRC)), [])

    def test_capture_does_not_depend_on_storage(self):
        # Storage can consume the replay decoder, not the other way around.
        self.assertEqual(sorted(pair for pair in source_includes(SRC)
                                if module(pair[0]) == "capture" and module(pair[1]) == "storage"), [])

    def test_production_module_graph_is_acyclic(self):
        self.assertTrue(SRC.is_dir())
        self.assertEqual(sorted(cyclic_includes(source_includes(SRC))), [])

    def test_every_module_is_on_the_architecture_map(self):
        text = (SRC.parent / "docs/architecture.md").read_text(encoding="utf-8")
        missing = [str(path.relative_to(SRC)) for path in sorted(SRC.rglob("*.h"))
                   if not re.search(rf"\b{path.stem}\b", text)
                   and not path.stem.endswith(("_Internal", "Internal", "Detail"))]
        self.assertEqual(missing, [], "add these modules to the map in docs/architecture.md")

    def test_folder_cycles_detect_a_cycle_hidden_by_a_sub_module_split(self):
        # input/BindingPattern.cpp is the split-out input-values module, so the
        # module graph stays acyclic while the folder graph cycles.
        pairs = {("input/BindingPattern.cpp", "storage/CaptureDatabase.h"),
                 ("storage/CaptureDatabase_Bindings.cpp", "input/BindingEditorModel.h")}
        self.assertEqual(cyclic_includes(pairs), set())
        self.assertEqual(folder_cycles(pairs), {("input", "storage")})

    def test_folder_cycles_are_the_recorded_exceptions(self):
        self.assertTrue(SRC.is_dir())
        found = folder_cycles(source_includes(SRC))
        self.assertEqual(sorted(found - set(KNOWN_FOLDER_CYCLES)), [],
                         "new cycle between top-level src folders")
        self.assertEqual(sorted(set(KNOWN_FOLDER_CYCLES) - found), [],
                         "recorded folder cycle is gone; drop its KNOWN_FOLDER_CYCLES entry")


if __name__ == "__main__":
    if sys.argv[1:] == ["--list-cyclic-includes"]:
        print(json.dumps(sorted(cyclic_includes(source_includes(SRC))), indent=2))
    elif sys.argv[1:] == ["--list-folder-cycles"]:
        print(json.dumps(sorted(folder_cycles(source_includes(SRC))), indent=2))
    else:
        unittest.main()
