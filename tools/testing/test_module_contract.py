"""Validate the request example in ADR 0001 and ratchet module boundaries."""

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


if __name__ == "__main__":
    if sys.argv[1:] == ["--list-cyclic-includes"]:
        print(json.dumps(sorted(cyclic_includes(source_includes(SRC))), indent=2))
    else:
        unittest.main()
