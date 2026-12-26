"""Check the settings reference generator and the committed document."""

import contextlib
import io
from pathlib import Path
import shutil
import tempfile
import unittest

import settings_reference as reference


class SettingsReferenceTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for path in (reference.KEYS, reference.DEFAULTS, reference.POLICY, reference.PLACEMENT):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(reference.ROOT / path, self.root / path)
        qml = self.root / reference.QML / "Main.qml"
        qml.parent.mkdir(parents=True)
        qml.write_text('app.config("ui.zoom_level", 0)', encoding="utf-8")
        (self.root / "docs").mkdir()

    def edit(self, path, old, new):
        text = (self.root / path).read_text(encoding="utf-8")
        self.assertEqual(text.count(old), 1, old)
        (self.root / path).write_text(text.replace(old, new), encoding="utf-8")

    def run_main(self, *arguments, root=None):
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors):
            code = reference.main(arguments, root or self.root)
        return code, errors.getvalue()

    def assert_rejected(self, message):
        with self.assertRaisesRegex(reference.SourceError, message):
            reference.render(self.root)

    def row(self, key):
        rows = [line for line in reference.render(self.root).splitlines()
                if line.startswith(f"| `{key}` |")]
        self.assertEqual(len(rows), 1, key)
        return [cell.strip() for cell in rows[0].split("|")[2:4]]

    def test_committed_document_is_current(self):
        self.assertEqual(self.run_main("--check", root=reference.ROOT), (0, ""))

    def test_values_follow_the_sources(self):
        self.assertEqual(self.row("storage.logs_root"), ['`""`', "GameHQ restart"])
        self.assertEqual(self.row("replay.profile.<game>"), ["none", "Replay buffer restart"])
        self.assertEqual(self.row("ui.window_x")[0], "`-2147483648`")
        self.assertEqual(self.row("internal.capture.encoder_reuse")[0], "`true`")

        self.edit(reference.DEFAULTS, "ConfigKeys::ReplayFps,               30 }",
                  "ConfigKeys::ReplayFps, 47 }")
        self.edit(reference.PLACEMENT, "kDefaultWidth = 1280", "kDefaultWidth = 1300")
        self.edit(reference.POLICY, "    ConfigKeys::ReplayFps,\n", "")
        self.edit(reference.POLICY, "    ConfigKeys::ReplayCursor,\n",
                  "    ConfigKeys::ReplayCursor,\n    ConfigKeys::ReplayFps,\n")
        self.assertEqual(self.row("replay.fps"), ["`47`", "Live"])
        self.assertEqual(self.row("ui.window_width")[0], "`1300`")

    def test_check_reports_a_stale_or_missing_document(self):
        code, errors = self.run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("stale", errors)
        self.assertEqual(self.run_main(), (0, ""))
        self.assertEqual(self.run_main("--check"), (0, ""))

        self.edit(reference.DEFAULTS, "ConfigKeys::SoundsVolume,            80 }",
                  "ConfigKeys::SoundsVolume, 70 }")
        before = (self.root / reference.OUTPUT).read_bytes()
        self.assertEqual(self.run_main("--check")[0], 1)
        self.assertEqual((self.root / reference.OUTPUT).read_bytes(), before)

    def test_unresolved_default_is_an_error(self):
        self.edit(reference.DEFAULTS, "ConfigKeys::SoundsVolume,            80 }",
                  "ConfigKeys::SoundsVolume, defaultVolume() }")
        self.assert_rejected(r"cannot resolve default defaultVolume\(\)")

    def test_unknown_declaration_is_an_error(self):
        self.edit(reference.KEYS, "namespace Group\n{",
                  'inline const QString Odd{ "odd.key" };\nnamespace Group\n{')
        self.assert_rejected("cannot parse: inline const QString Odd")

    def test_key_without_default_or_policy_is_an_error(self):
        self.edit(reference.POLICY, "    ConfigKeys::SoundsVolume,\n", "")
        self.assert_rejected("disagree about SoundsVolume")
        self.edit(reference.DEFAULTS,
                  "        { ConfigKeys::SoundsVolume,            80 },\n", "")
        self.assert_rejected("sounds.volume has no default")

    def test_changed_policy_logic_is_an_error(self):
        self.edit(reference.POLICY, "if (key == ConfigKeys::StorageLogsRoot)",
                  "if (key.endsWith(ConfigKeys::StorageLogsRoot))")
        self.assert_rejected("changed shape")

    def test_purpose_table_must_match_the_keys(self):
        self.edit(reference.KEYS, '"sounds.volume"', '"sounds.level"')
        self.assert_rejected("PURPOSE misses sounds.level")
        self.edit(reference.KEYS, '"sounds.level"', '"sounds.volume"')
        (self.root / reference.QML / "Main.qml").write_text("", encoding="utf-8")
        self.assert_rejected("PURPOSE has unknown ui.zoom_level")


if __name__ == "__main__":
    unittest.main()
