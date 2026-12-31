"""Generate docs/settings-reference.md from the C++ settings sources.

Keys come from src/config/ConfigKeys.h, defaults from ConfigManager::defaults()
and the apply timing from SettingsApplyPolicy.cpp. Anything the parser does not
recognize is an error, so a changed source cannot produce a wrong table. Only
the purpose of each key (PURPOSE) and refinements of its timing (TIMING_NOTE)
are written here, because no source states them in a parseable form.

    python tools/testing/settings_reference.py            write the document
    python tools/testing/settings_reference.py --check    fail when it is stale
"""

import argparse
import json
from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[2]
KEYS = "src/config/ConfigKeys.h"
DEFAULTS = "src/config/ConfigManager.cpp"
POLICY = "src/config/SettingsApplyPolicy.cpp"
PLACEMENT = "src/core/WindowPlacement.h"
QML = "src/ui/qml"
OUTPUT = "docs/settings-reference.md"

ACTION_LABEL = {
    "ApplyLive": "Live",
    "RestartReplayBuffer": "Replay buffer restart",
    "RestartApplication": "GameHQ restart",
}

PURPOSE = {
    "capture.mode": "Which windows may be captured: `only_in_games`, `whitelist` (only `capture.allowed_executables`) or `always`.",
    "capture.background": "Keep capturing the last eligible game after switching to another app.",
    "capture.allowed_executables": "Executable paths that may be captured while `capture.mode` is `whitelist`.",
    "capture.hide_border": "Ask Windows to hide its capture border.",
    "capture.screenshot_format": "Screenshot file format: `jpg` or `png`.",
    "capture.jpeg_quality": "JPEG quality, 1-100; used only for `jpg` screenshots.",
    "capture.screenshot_sound": "Play a sound when a screenshot is saved.",
    "capture.screenshot_notify": "Show a notification when a screenshot is saved.",
    "capture.screenshot_cursor": "Include the Windows mouse pointer in screenshots.",
    "replay.clip_sound": "Play a sound when a clip is saved.",
    "replay.clip_notify": "Show a notification when a clip is saved.",
    "replay.resolution": "Largest encoded replay size, as `<width>x<height>`.",
    "replay.fps": "Target replay frame rate.",
    "replay.bitrate_mbps": "Replay video bitrate in Mbps; not in the UI.",
    "replay.length_seconds": "Length of the rolling replay buffer in seconds.",
    "replay.segment_seconds": "Length of one replay cache segment in seconds; not in the UI.",
    "replay.auto": "Start the replay buffer automatically while an eligible game is in the foreground.",
    "replay.cursor": "Include the Windows mouse pointer in replays.",
    "replay.manual_idle_s": "Seconds a buffer started by hand may stay idle before it stops.",
    "replay.profile.<game>": "Recording quality for one game: a frame-rate and bitrate preset that overrides `replay.fps` and `replay.bitrate_mbps`. `<game>` is a hash of the executable path. See [replay-buffer.md](replay-buffer.md#config).",
    "input.share_hold_ms": "Former name of `input.default_hold_ms`; an old value is migrated once.",
    "input.default_hold_ms": "How long a button must be held to count as a hold, in milliseconds.",
    "input.multi_tap_interval_ms": "Longest gap between the taps of a multi-tap, in milliseconds.",
    "input.chord_window_ms": "Time allowed for pressing all buttons of a chord, in milliseconds.",
    "input.modern_controller_support": "Modern controller providers: `auto` or `off`.",
    "input.view_back_capture_fallback": "Per controller: whether View/Back may stand in for a missing Share button.",
    "input.steam_conflict_help": "Offer help when Steam Input may also react to a GameHQ shortcut.",
    "input.steam_conflict_ack.<Steam AppID>": "Steam Input conflict help already reviewed or hidden for one game.",
    "audio.enabled": "Legacy audio switch; `false` still means off while `audio.source` is `auto`.",
    "audio.source": "Replay audio source: `auto`, `game`, `desktop` or `off`.",
    "storage.screenshots_root": "Folder for new screenshots; empty uses the managed default.",
    "storage.clips_root": "Folder for new clips; empty uses the managed default.",
    "storage.logs_root": "Folder for logs and crash dumps; empty uses the profile default.",
    "library.auto_remove_imports": "Remove a watched folder's imported records when it is unwatched; files are never touched.",
    "startup.enabled": "Start GameHQ with Windows.",
    "startup.minimized": "Start without opening the main window.",
    "sounds.enabled": "Master switch for all sounds.",
    "sounds.volume": "Volume of navigation and dialog sounds, in percent.",
    "sounds.capture_volume": "Volume of capture feedback sounds, in percent.",
    "tray.close_to_tray": "Closing the main window keeps GameHQ running in the tray.",
    "tray.minimize_to_tray": "Minimizing the main window hides it to the tray.",
    "notifications.enabled": "Master switch for in-app toast notifications.",
    "notifications.capture_received": "Show a toast the moment a screenshot or clip is requested.",
    "notifications.steam_input": "Show the in-game Steam Input conflict toast.",
    "notifications.controller_hidden": "Warn when another program hides the controller from GameHQ.",
    "share.external_providers": "Let other programs on this PC register Share destinations.",
    "share.enabled": "Master switch for sharing.",
    "share.provider.<provider>.enabled": "Show one Share destination; it is shown when there is no entry.",
    "ui.language": "Interface language, or `system` to follow Windows.",
    "ui.tray_status_display": "Recording status on the tray icon: `badge`, `replace` or `static`.",
    "ui.page": "Last opened page: `gallery` or `settings`.",
    "ui.settings_category": "Last opened Settings category.",
    "ui.gallery_filter_category": "Last gallery category filter.",
    "ui.gallery_filter_game": "Last gallery game filter, as a game id; `-1` means every game.",
    "ui.overlay_filter.<game id>": "Last overlay category for one game; no entry means all.",
    "ui.main_sidebar_mode": "Main window sidebar: `auto`, `expanded` or `collapsed`.",
    "ui.overlay_sidebar_mode": "Overlay sidebar: `auto`, `expanded` or `collapsed`.",
    "ui.main_sidebar_width": "Width of the expanded main window sidebar, in logical pixels.",
    "ui.overlay_sidebar_width": "Width of the expanded overlay sidebar, in logical pixels.",
    "ui.pinned_games": "Games pinned to the top of the sidebars, in pin order.",
    "ui.main_tools_collapsed": "Fold the Help, About, Support and language entries in the main sidebar.",
    "ui.overlay_show_hints": "Show the control hints at the bottom of the overlay.",
    "ui.overlay_margin_left": "Left overlay margin, in logical pixels.",
    "ui.overlay_margin_top": "Top overlay margin, in logical pixels.",
    "ui.overlay_margin_right": "Right overlay margin, in logical pixels.",
    "ui.overlay_margin_bottom": "Bottom overlay margin, in logical pixels.",
    "ui.overlay_thumbnail_scale": "Size of the overlay capture-strip thumbnails, in percent.",
    "ui.overlay_spacing": "Gap between overlay panels, in logical pixels.",
    "ui.window_x": "Saved left edge of the main window; the default means it was never placed.",
    "ui.window_y": "Saved top edge of the main window; the default means it was never placed.",
    "ui.window_width": "Saved width of the main window.",
    "ui.window_height": "Saved height of the main window.",
    "ui.zoom_level": "Saved gallery tile size, in pixels.",
    "theme.main_scale": "Main window interface size, in percent.",
    "theme.overlay_scale": "Overlay interface size, in percent.",
    "theme.active_skin": "Active color skin.",
    "theme.window_style": "Main window frame: `compact` (no header), `seamless`, `raised` or `classic` (the Windows title bar).",
    "theme.overlay_scrim_strength": "Dimming behind the overlay, in percent of the skin's own dimming.",
    "updates.check_automatically": "Check for updates automatically.",
    "updates.skipped_version": "Update version the user chose to skip.",
    "updates.include_betas": "Also offer beta releases.",
    "internal.capture_root_history": "Capture folders used earlier, so their files stay recognized.",
    "internal.updates.etag": "Cached release-list tag for update checks.",
    "internal.updates.last_check_utc": "Time of the last completed update check.",
    "internal.updates.next_allowed_check_utc": "End of the update server's rate-limit cooldown.",
    "internal.updates.last_seen_version": "Reserved for the post-update greeting.",
    "internal.updates.pending_post_update_version": "Updated version whose greeting has not been shown yet.",
    "internal.ui.whats_new_seen_version": "Version whose What's New notes were last closed.",
    "internal.capture.experimental_hdr": "Emergency switch for HDR capture.",
    "internal.capture.encoder_reuse": "Keep one hardware encoder for a whole recording; `false` creates one per segment.",
}

# Appended to the policy's own answer where the reader of the value adds a
# condition the policy does not express.
TIMING_NOTE = {
    "capture.hide_border": "from the next capture session",
    "startup.enabled": "at the next Windows sign-in",
    "startup.minimized": "at the next start",
    "share.external_providers": "read only when GameHQ starts",
    "internal.capture.experimental_hdr": "from the next capture session",
    "internal.capture.encoder_reuse": "from the next capture session",
}

INTRO = """\
# Settings reference

<!-- Generated by tools/testing/settings_reference.py. Do not edit by hand. -->

Every key GameHQ keeps in `config.json`, with its built-in default and when a
change takes effect. A value equal to its default is normally not stored.

This file is generated from `src/config/ConfigKeys.h`,
`ConfigManager::defaults()` and `src/config/SettingsApplyPolicy.cpp`. After
changing one of them, run `python tools/testing/settings_reference.py`.

**Takes effect**

- **Live** - no restart; the feature that owns the setting uses the new value
  at once or the next time it needs it.
- **Replay buffer restart** - a running replay buffer restarts once by itself.
- **GameHQ restart** - the change waits until GameHQ is started again.
"""

SECTIONS = (
    ("Settings", "", "settings"),
    ("Keys without a built-in default",
     "One entry per game or destination, or a value written only once it is used.\n\n",
     "dynamic"),
    ("Internal state",
     "Kept by GameHQ itself, not shown in Settings and preserved by "
     "**Restore all defaults**.\n\n", "internal"),
)


class SourceError(Exception):
    """A source could not be understood, or the tables here do not match it."""


def read(root, path):
    try:
        return (root / path).read_text(encoding="utf-8")
    except OSError as error:
        raise SourceError(f"{path}: cannot read: {error}") from error


def strip_comments(text):
    return re.sub(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/',
                  lambda match: match[1] or " ", text, flags=re.S)


def only(pattern, text, path, what):
    found = re.findall(pattern, text, flags=re.S)
    if len(found) != 1:
        raise SourceError(f"{path}: expected one {what}, found {len(found)}")
    return found[0]


def consume(pattern, text, path):
    """Match `pattern` back to back over all of `text`; a gap is an error."""
    matches, position = [], 0
    expression = re.compile(r"\s*" + pattern, re.S)
    while text[position:].strip():
        match = expression.match(text, position)
        if not match:
            snippet = " ".join(text[position:].split())[:80]
            raise SourceError(f"{path}: cannot parse: {snippet}")
        matches.append(match)
        position = match.end()
    return matches


def unique(pairs, path):
    result = {}
    for name, value in pairs:
        if name in result:
            raise SourceError(f"{path}: {name} appears twice")
        result[name] = value
    return result


def parse_keys(root):
    """Return ({constant: key}, {constant: hidden default})."""
    body = only(r"namespace ConfigKeys\s*\{(.*?)namespace Group\s*\{",
                strip_comments(read(root, KEYS)), KEYS, "ConfigKeys namespace")
    declarations = consume(
        r'inline constexpr (?:QLatin1StringView (?P<name>\w+)\{\s*"(?P<key>[^"\\]+)"\s*\}'
        r"|bool (?P<flag>\w+)Default\{\s*(?P<value>true|false)\s*\});", body, KEYS)
    keys = unique(((m["name"], m["key"]) for m in declarations if m["name"]), KEYS)
    unique(((key, name) for name, key in keys.items()), KEYS)
    hidden = unique(((m["flag"], m["value"] == "true") for m in declarations if m["flag"]), KEYS)
    for name in hidden:
        if name not in keys:
            raise SourceError(f"{KEYS}: {name}Default has no key {name}")
    return keys, hidden


def parse_value(text, placement):
    if text in ("true", "false") or re.fullmatch(r'-?\d+|"[^"\\]*"', text):
        return json.loads(text)
    if re.fullmatch(r"QJsonArray\s*(\{\s*\}|\(\s*\))", text):
        return []
    if re.fullmatch(r"QJsonObject\s*(\{\s*\}|\(\s*\))", text):
        return {}
    constant = re.fullmatch(r"WindowPlacement::(\w+)", text)
    if constant:
        value = only(rf"inline constexpr int {constant[1]} = ([^;]+);",
                     placement, PLACEMENT, constant[1])
        if value == "std::numeric_limits<int>::min()":
            return -2**31
        if re.fullmatch(r"-?\d+", value):
            return int(value)
        raise SourceError(f"{PLACEMENT}: cannot resolve {constant[1]} = {value}")
    raise SourceError(f"{DEFAULTS}: cannot resolve default {text}")


def parse_defaults(root):
    """Return {constant: value} from ConfigManager::defaults()."""
    body = only(r"QJsonObject ConfigManager::defaults\(\)\s*\{\s*return \{(.*?)\};\s*\}",
                strip_comments(read(root, DEFAULTS)), DEFAULTS, "defaults() table")
    placement = strip_comments(read(root, PLACEMENT))
    entries = consume(
        r'\{\s*ConfigKeys::(\w+)\s*,\s*((?:"[^"\\]*"|\{\s*\}|[^{}",])+?)\s*\}\s*(?:,|$)',
        body, DEFAULTS)
    return unique(((m[1], parse_value(m[2], placement)) for m in entries), DEFAULTS)


def parse_policy(root):
    """Return ({constant: action}, {key prefix: action}, action of any other key)."""
    text = strip_comments(read(root, POLICY))
    arrays = {}
    for name, body in re.findall(r"constexpr std::array (\w+)\s*\{(.*?)\};", text, flags=re.S):
        arrays[name] = [m[1] for m in consume(r"ConfigKeys::(\w+)\s*(?:,|$)", body, POLICY)]
    if arrays.keys() != {"restartKeys", "liveKeys"}:
        raise SourceError(f"{POLICY}: unexpected key lists {sorted(arrays)}")

    body = only(r"SettingsApplyPolicy::actionFor\(const QString& key\)\s*\{(.*?)\n\}",
                text, POLICY, "actionFor()")
    match = re.fullmatch(
        r"(?P<single>(?:\s*if \(key == ConfigKeys::\w+\)\s*return Action::\w+;)*)"
        r'\s*return \(key\.startsWith\(QLatin1StringView\("(?P<prefix>[^"\\]+)"\)\)'
        r"\s*\|\| contains\(restartKeys, key\)\)"
        r"\s*\? Action::(?P<listed>\w+)\s*: Action::(?P<other>\w+);\s*", body)
    if not match:
        raise SourceError(f"{POLICY}: actionFor() changed shape; update the parser")
    pairs = re.findall(r"ConfigKeys::(\w+)\)\s*return Action::(\w+)", match["single"])
    pairs += [(name, match["listed"]) for name in arrays["restartKeys"]]
    pairs += [(name, match["other"]) for name in arrays["liveKeys"]]
    actions = unique(pairs, POLICY)
    for action in {*actions.values(), match["listed"], match["other"]}:
        if action not in ACTION_LABEL:
            raise SourceError(f"{POLICY}: unknown action {action}")
    return actions, {match["prefix"]: match["listed"]}, match["other"]


def parse_qml_keys(root):
    """Return the literal keys QML reads or writes through `app`."""
    keys = set()
    for path in sorted((root / QML).rglob("*.qml")):
        text = strip_comments(path.read_text(encoding="utf-8"))
        keys.update(re.findall(r'\bapp\.(?:config|setConfig)\(\s*"([^"]+)"\s*[,)]', text))
        keys.update(re.findall(r'\bconfigKey:\s*"([^"]+)"', text))
    return keys


def documented_names(names):
    """Map key prefixes to the `prefix.<item>` spelling PURPOSE uses for them."""
    result = {}
    for name in PURPOSE:
        prefix, separator, rest = name.partition("<")
        if separator:
            result[prefix] = (name, rest.partition(">")[2])
    missing = sorted(set(names) - result.keys())
    if missing:
        raise SourceError(f"PURPOSE has no entry for the key prefix {', '.join(missing)}")
    return result


def collect(root):
    """Return {section: [(key, default text, timing, purpose)]}."""
    keys, hidden = parse_keys(root)
    defaults = parse_defaults(root)
    actions, policy_prefixes, other = parse_policy(root)
    for path, names in ((DEFAULTS, defaults), (POLICY, actions)):
        unknown = sorted(names.keys() - keys.keys())
        if unknown:
            raise SourceError(f"{path}: not declared in {KEYS}: {', '.join(unknown)}")
    if defaults.keys() != actions.keys():
        raise SourceError("defaults() and SettingsApplyPolicy disagree about "
                          + ", ".join(sorted(defaults.keys() ^ actions.keys())))

    suffixes = {key for name, key in keys.items() if name.endswith("Suffix")}
    prefixes = {key: other for name, key in keys.items() if name.endswith("Prefix")}
    prefixes.update(policy_prefixes)
    names = documented_names(prefixes)
    used_suffixes = {names[prefix][1] for prefix in prefixes} - {""}
    if used_suffixes != suffixes:
        raise SourceError(f"PURPOSE and {KEYS} disagree about key suffixes: "
                          + ", ".join(sorted(used_suffixes ^ suffixes)))

    rows = {"settings": [], "dynamic": [], "internal": []}
    for name, key in keys.items():
        if name.endswith(("Prefix", "Suffix")):
            continue
        if name in defaults:
            if name in hidden:
                raise SourceError(f"{key} has two defaults")
            rows["settings"].append((key, defaults[name], actions[name]))
        elif key.startswith("internal."):
            rows["internal"].append((key, hidden.get(name), other))
        else:
            raise SourceError(f"{key} has no default in {DEFAULTS}")
    rows["dynamic"] += [(names[prefix][0], None, action) for prefix, action in prefixes.items()]
    rows["dynamic"] += [(key, None, other)
                        for key in sorted(parse_qml_keys(root) - set(keys.values()))]
    rows["dynamic"].sort()

    listed = {row[0] for section in rows.values() for row in section}
    for table, problems in (("PURPOSE misses", listed - PURPOSE.keys()),
                            ("PURPOSE has unknown", PURPOSE.keys() - listed),
                            ("TIMING_NOTE has unknown", TIMING_NOTE.keys() - listed)):
        if problems:
            raise SourceError(f"{table} {', '.join(sorted(problems))}")
    return rows


def render(root):
    parts = [INTRO]
    rows = collect(root)
    for title, lead, section in SECTIONS:
        parts.append(f"\n## {title}\n\n{lead}"
                     "| Key | Default | Takes effect | Purpose |\n|---|---|---|---|\n")
        for key, default, action in rows[section]:
            shown = "none" if default is None else f"`{json.dumps(default)}`"
            timing = ACTION_LABEL[action]
            if key in TIMING_NOTE:
                timing += f" ({TIMING_NOTE[key]})"
            parts.append(f"| `{key}` | {shown} | {timing} | {PURPOSE[key]} |\n")
    return "".join(parts)


def main(arguments=None, root=ROOT):
    parser = argparse.ArgumentParser(description="Generate " + OUTPUT)
    parser.add_argument("--check", action="store_true",
                        help="fail when the document is stale instead of writing it")
    options = parser.parse_args(arguments)
    output = root / OUTPUT
    try:
        text = render(root)
        if options.check and (not output.is_file() or read(root, OUTPUT) != text):
            raise SourceError(f"{OUTPUT} is stale; run python tools/testing/settings_reference.py")
    except SourceError as error:
        print(f"settings reference: {error}", file=sys.stderr)
        return 1
    if not options.check:
        output.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
