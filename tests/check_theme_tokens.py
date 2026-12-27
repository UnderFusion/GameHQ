#!/usr/bin/env python3
"""Guard: no hardcoded visual values in production QML.

Rule (docs/design-system.md section 0): every visual value used by the app comes
from src/ui/qml/Theme.qml. This scan looks for the four kinds of literal that
kept leaking into components -- border widths, corner radii, pixel font sizes
and animation durations -- in production QML outside Theme.qml and themes/.

A literal is a *finding* when it is the value itself:

    radius: 3
    border.width: root.selected ? 2 : 1

A literal inside a larger expression is an operation on a value, not a value,
and is reported separately as informational (a clamp or an adjustment):

    radius: Math.max(0, card.radius - card.border.width)
    anchors.margins: Math.max(1, Theme.borderWidth) + 1

The informative channel also covers `border.width: Theme.borderWidth + 1`, the
established focus-ring idiom: the skin's hairline plus one.

It also verifies that every `Theme.<name>` reference resolves to a property
declared in Theme.qml, so a token that is renamed or never added fails here
instead of at first paint.

Usage:
    python tests/check_theme_tokens.py [repo-root]

Exit codes: 0 clean, 1 findings, 2 scan could not run.
"""

import io
import os
import re
import sys

# Directories/files that are allowed to spell out numbers: Theme.qml is the
# token table, themes/ holds the per-skin values of the skinnable tokens.
TOKEN_FILES = {'Theme.qml'}
TOKEN_DIRS = {'themes'}

# property -> why it must be a token
PROPERTIES = [
    ('border.width', 'border width'),
    ('radius', 'corner radius'),
    ('font.pixelSize', 'pixel font size'),
    ('duration', 'animation duration'),
]

NUMBER = r'-?\d+(?:\.\d+)?'


def _number_spans(text):
    """Yield (start, end, literal) for every standalone number in text."""
    for match in re.finditer(r'(?<![\w.])(' + NUMBER + r')(?![\w.])', text):
        yield match.start(1), match.end(1), match.group(1)


def _neighbour(text, index, step):
    """The nearest non-space character at or beyond index, scanning by step."""
    while 0 <= index < len(text):
        if not text[index].isspace():
            return text[index]
        index += step
    return None


def classify_value(text):
    """Split a right-hand side into (findings, informational) literals.

    A literal is a finding when it stands alone as the whole value or as one
    branch of a ternary; anything else is part of an expression.
    """
    findings, informational = [], []
    spans = list(_number_spans(text))
    for start, end, literal in spans:
        before = _neighbour(text, start - 1, -1)
        after = _neighbour(text, end, 1)
        standalone = before is None
        branch = before in ('?', ':') and (after is None or after in (')', '?', ':', ','))
        if standalone or branch:
            findings.append(literal)
        else:
            informational.append(literal)
    return findings, informational


def _strip_line_comment(line):
    """Drop a trailing `//` comment that is not inside a string.

    QML blocks use `//`; a URL or a glyph can legitimately contain `//`, so the
    scan only stops at a `//` that follows whitespace and is not quoted.
    """
    quoted = False
    index = 0
    while index < len(line):
        char = line[index]
        if char == '"':
            quoted = not quoted
        elif char == '/' and not quoted and line[index:index + 2] == '//':
            if index == 0 or line[index - 1].isspace():
                return line[:index]
        index += 1
    return line


def _iter_files(root):
    qml_root = os.path.join(root, 'src', 'ui', 'qml')
    if not os.path.isdir(qml_root):
        raise IOError('not a GameHQ checkout: %s' % qml_root)
    for dirpath, dirnames, filenames in os.walk(qml_root):
        dirnames[:] = sorted(d for d in dirnames if d not in TOKEN_DIRS)
        for name in sorted(filenames):
            if name.endswith('.qml') and name not in TOKEN_FILES:
                yield os.path.join(dirpath, name)


def _read(path):
    with io.open(path, encoding='utf-8') as handle:
        return handle.read().split('\n')


def scan_literals(root):
    """Return (findings, informational) as lists of (relpath, line, prop, lit)."""
    findings, informational = [], []
    for path in _iter_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, '/')
        for number, raw in enumerate(_read(path), 1):
            line = _strip_line_comment(raw)
            if ':' not in line:
                continue
            for prop, _ in PROPERTIES:
                pattern = r'(?<![\w.])' + re.escape(prop) + r'\s*:'
                for match in re.finditer(pattern, line):
                    value = line[match.end():]
                    hits, soft = classify_value(value)
                    for literal in hits:
                        findings.append((rel, number, prop, literal))
                    for literal in soft:
                        informational.append((rel, number, prop, literal))
    return findings, informational


def declared_tokens(root):
    """Every property and function name Theme.qml exposes."""
    path = os.path.join(root, 'src', 'ui', 'qml', 'Theme.qml')
    names = set()
    for line in _read(path):
        match = re.match(r'\s*(?:(?:readonly\s+)?property\s+\w+\s+(\w+)\s*:|function\s+(\w+)\s*\()',
                         line)
        if match:
            names.add(match.group(1) or match.group(2))
    return names


def scan_references(root):
    """Theme.<name> references that Theme.qml does not declare."""
    names = declared_tokens(root)
    missing = []
    pattern = re.compile(r'(?<![\w.])Theme\.(\w+)')
    for path in _iter_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, '/')
        for number, raw in enumerate(_read(path), 1):
            for match in pattern.finditer(_strip_line_comment(raw)):
                if match.group(1) not in names:
                    missing.append((rel, number, match.group(1)))
    return missing


def alternatives(prop):
    """The tokens that can stand in for this property."""
    return {
        'border.width': 'borderWidthNone / borderWidthHairline / borderWidthSoft '
                        '/ borderWidthStrong / borderWidth',
        'radius': 'radiusMicro / radiusXS / radiusBar / radiusS / radiusM / '
                  'radiusL / radiusPill',
        'font.pixelSize': 'fontHero / fontDisplay / fontTitle / fontH3 / '
                          'fontBody / fontCaption / fontGlyph',
        'duration': 'durFast / durNormal / durSlow / durFlash / durFlashFade',
    }[prop]


def main(argv):
    root = os.path.abspath(argv[1]) if len(argv) > 1 else os.path.dirname(
        os.path.dirname(os.path.abspath(__file__)))
    try:
        findings, informational = scan_literals(root)
        missing = scan_references(root)
    except IOError as error:
        sys.stderr.write(str(error) + '\n')
        return 2

    for rel, number, prop, literal in findings:
        print('%s:%d: %s: %s -- use one of %s'
              % (rel, number, prop, literal, alternatives(prop)))
    if findings:
        print('')
        print('%d hardcoded visual value(s) in production QML.' % len(findings))

    for rel, number, name in missing:
        print('%s:%d: Theme.%s is not declared in Theme.qml' % (rel, number, name))
    if missing:
        print('')
        print('%d unresolved Theme reference(s).' % len(missing))

    if informational:
        print('')
        print('Informational: %d literal(s) inside a larger expression '
              '(clamps, adjustments, focus-ring offsets):' % len(informational))
        for rel, number, prop, literal in informational:
            print('  %s:%d: %s ... %s' % (rel, number, prop, literal))

    if findings or missing:
        return 1
    print('OK: no hardcoded border widths, radii, pixel font sizes or '
          'durations in production QML.')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
