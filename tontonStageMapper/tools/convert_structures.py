#!/usr/bin/env python3
"""One-shot migration to tontonOSC: songs/<Song>/structure.xml -> songs/<Song>/programmes.xml, and the
`Sceno: '<Song>/<programme>'` headers of the parts in the tlm songs (data/strudel/*.js).

Each passage of a tlm song(...) is matched with a <songpart> of the structure:
- when the tlm song lasts as many beats as the structure, by its position (tlm may have cut a songpart in
  two: each passage then shows its share of the songpart, its layers and the video shifted);
- otherwise by the part labels as they were when the parts were imported from the structures
  (--old-labels: a copy of the .js from before the labels were renamed) and the lengths (see align()).
The programme of a passage is the content of its songpart: its <layers>, or the classic main clip /
<clips> / <shader> as layers. The main clip of the song becomes a "clip" layer that
starts where the part starts in the video (from, in seconds), so a loop or a jump replays the right segment.

Passages that show the same thing share a programme. A part played several times with different
programmes (a part of a song with a main clip, always) gets a copy for each other passage:
`const Ver_2 = Ver.programs({ Sceno: 'Jonathan/Ver 2' })`, used in song(...) instead.

    tools/convert_structures.py --songs ~/MJP/data/songs --tlm ~/dev/tontonLiveMachine/data \
        --old-labels <copy of data/strudel before the renaming> [--apply]

Without --apply, prints what it would do.
"""
import argparse
import difflib
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

# tlm song -> folder in songs/ (default: the same name); a backup version shows the same visuals
FOLDERS = {
    'DPALST_backup': 'DPALST_rave',
}


def folder_of(song, songs_dir):
    if song in FOLDERS:
        return FOLDERS[song]
    if (songs_dir / song).is_dir():
        return song
    if song.endswith('_backup') and (songs_dir / song[:-len('_backup')]).is_dir():
        return song[:-len('_backup')]
    return None


def norm(label):
    return re.sub(r'\s+', ' ', label.strip())


# ── tlm songs ──────────────────────────────────────────────────────────────

PART_DECL = re.compile(r"^const\s+(\w+)\s*=\s*part\('([^']*)'\s*,", re.M)
DERIVED_DECL = re.compile(r"^const\s+(\w+)\s*=\s*(\w+)\.programs\(\s*\{", re.M)


def matching(src, i, open_c, close_c):
    """Index of the bracket closing the one at src[i]."""
    depth = 0
    quote = None
    while i < len(src):
        c = src[i]
        if quote:
            if c == '\\':
                i += 1
            elif c == quote:
                quote = None
        elif c in '\'"`':
            quote = c
        elif c == '/' and src[i:i + 2] == '//':
            i = src.index('\n', i)
            continue
        elif c == open_c:
            depth += 1
        elif c == close_c:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    raise ValueError('unbalanced')


def top_level_args(src, open_paren):
    """[(start, end)] of the arguments of the call whose '(' is at open_paren."""
    close = matching(src, open_paren, '(', ')')
    args, depth, quote, start, i = [], 0, None, open_paren + 1, open_paren + 1
    while i < close:
        c = src[i]
        if quote:
            if c == '\\':
                i += 1
            elif c == quote:
                quote = None
        elif c in '\'"`':
            quote = c
        elif c == '/' and src[i:i + 2] == '//':
            i = src.index('\n', i)
            continue
        elif c in '([{':
            depth += 1
        elif c in ')]}':
            depth -= 1
        elif c == ',' and depth == 0:
            args.append((start, i))
            start = i + 1
        i += 1
    args.append((start, close))
    return [(a, b) for a, b in args if src[a:b].strip()], close


def cycles(text):
    """A part length: 8, 13/4, 7/2."""
    num, _, den = text.strip().partition('/')
    return float(num) / float(den or 1)


class TlmSong:
    def __init__(self, path):
        self.path = path
        self.src = path.read_text()
        self.labels = {m.group(1): m.group(2) for m in PART_DECL.finditer(self.src)}
        self.cycles = {}
        for m in PART_DECL.finditer(self.src):
            args, _ = top_level_args(self.src, self.src.index('(', m.start()))
            self.cycles[m.group(1)] = cycles(self.src[args[1][0]:args[1][1]])
        self.derived = {m.group(1): m.group(2) for m in DERIVED_DECL.finditer(self.src)}
        m = re.search(r"^song\(", self.src, re.M)
        if not m:
            raise ValueError(f'{path.name}: no song(...)')
        args, _ = top_level_args(self.src, m.end() - 1)
        self.name = self.src[args[0][0]:args[0][1]].strip().strip("'\"")
        # passages: (start, end of the identifier in the source, identifier)
        self.passages = []
        for a, b in args[1:]:
            text = self.src[a:b]
            ident = re.match(r'\s*(\w+)', text)
            if not ident:
                raise ValueError(f'{path.name}: passage not understood: {text.strip()}')
            self.passages.append((a + ident.start(1), a + ident.end(1), ident.group(1)))

    def source(self, const):
        """The part const a derived const comes from."""
        seen = set()
        while const in self.derived and const not in seen:
            seen.add(const)
            const = self.derived[const]
        return const

    def label(self, const):
        """Label of a part const (a derived const: the label of its source)."""
        return self.labels.get(self.source(const))

    def beats(self, const):
        return self.cycles[self.source(const)] * 4  # setcpm(bpm/4): 4 beats a cycle


# ── structures ─────────────────────────────────────────────────────────────

class SongPart:
    pass


def text_of(element, tag, default=None):
    child = element.find(tag)
    return child.text.strip() if child is not None and child.text is not None else default


def read_structure(folder_dir):
    root = ET.parse(folder_dir / 'structure.xml').getroot()
    mapping = text_of(root.find('mapping'), 'setup') if root.find('mapping') is not None else None
    groups = root.find('groups')
    parts = []
    beat = 0.0
    seconds = 0.0
    for e in root.find('songparts').findall('songpart'):
        p = SongPart()
        p.desc = text_of(e, 'desc', '')
        p.bpm = float(text_of(e, 'bpm', '120'))
        length = text_of(e, 'length') or text_of(e, 'tick_len')
        if length is not None:
            p.start = beat
            p.length = float(length)
        else:
            p.start = float(text_of(e, 'tick', '0'))
            p.length = None
        p.element = e
        parts.append(p)
        beat = p.start + (p.length or 0)
    # lengths of parts given by an absolute tick: up to the next one
    for p, q in zip(parts, parts[1:]):
        if p.length is None:
            p.length = q.start - p.start
    if parts and parts[-1].length is None:
        parts[-1].length = 0
    for p in parts:
        p.seconds = seconds
        seconds += p.length * 60.0 / p.bpm
    return mapping, groups, parts


def fmt(x):
    return ('%.3f' % x).rstrip('0').rstrip('.')


def beats_value(text):
    """12, 12.5, 3/8, 12+3/8 (as in Stage Mapper)."""
    total = 0.0
    for term in text.split('+'):
        num, _, den = term.strip().partition('/')
        total += float(num) / float(den or 1)
    return total


def shifted(layers, offset):
    """Layers seen from `offset` beats into their part: start / end moved, the ones already over dropped."""
    if offset <= 0:
        return layers
    out = []
    for attrs in layers:
        attrs = dict(attrs)
        if 'end' in attrs:
            end = beats_value(attrs['end']) - offset
            if end <= 0:
                continue
            attrs['end'] = fmt(end)
        if 'start' in attrs:
            start = beats_value(attrs['start']) - offset
            if start > 0:
                attrs['start'] = fmt(start)
            else:
                del attrs['start']
        out.append(attrs)
    return out


def programme_layers(part, has_clip, notes, offset=0.0):
    """The layers of a songpart seen from `offset` beats into it, as a list of attribute dicts."""
    e = part.element
    from_seconds = fmt(part.seconds + offset * 60.0 / part.bpm)
    layers = e.find('layers')
    if layers is not None and len(layers):
        out = []
        for layer in layers.findall('layer'):
            attrs = dict(layer.attrib)
            if attrs.get('type') == 'clip':
                attrs['from'] = from_seconds
            out.append(attrs)
        return shifted(out, offset)

    out = []
    if has_clip:
        out.append({'type': 'clip', 'from': from_seconds, 'fit': 'stretch'})
    clips = e.find('clips')
    if clips is not None and len(clips.findall('clip')):
        reaffect = text_of(e, 'reaffect_screen_every', '8')
        if text_of(e, 'same_clip_on_all_screens', '0') == '1':
            notes.append(f'"{part.desc}": same_clip_on_all_screens not converted (each screen its own clip)')
        windows = {}
        for clip in clips.findall('clip'):
            file = text_of(clip, 'file', '')
            if not file:
                continue
            fps = text_of(clip, 'fps', '2')
            start = text_of(clip, 'display_start')
            end = text_of(clip, 'display_end')
            window = (fps, None, None)
            if start is not None and end is not None:
                window = (fps, float(start) - part.start, float(end) - part.start)
            windows.setdefault(window, []).append(file)
        if len(windows) > 1:
            notes.append(f'"{part.desc}": clips with different windows: one layer per window, '
                         'each layer spreads its clips over all the screens')
        for (fps, start, end), files in windows.items():
            attrs = {'type': 'clips', 'files': ','.join(files), 'fps': fps, 'fit': 'stretch'}
            if reaffect != '0' and len(files) > 1:
                attrs['reaffect'] = reaffect
            if start is not None:
                if start > 0:
                    attrs['start'] = fmt(start)
                if end < part.length:
                    attrs['end'] = fmt(end)
            out.append(attrs)
    shader = text_of(e, 'shader')
    if shader:
        out.append({'type': 'shader', 'name': shader})
    return shifted(out, offset)


def programme_key(part, layers):
    extend = text_of(part.element, 'extend_display', '0') == '1'
    return (extend, tuple(tuple(sorted(l.items())) for l in layers))


# ── conversion ─────────────────────────────────────────────────────────────

class Folder:
    """The programmes written into one songs/<Song>/programmes.xml."""

    def __init__(self, name, songs_dir):
        self.name = name
        self.dir = songs_dir / name
        self.mapping, self.groups, self.parts = read_structure(self.dir)
        self.has_clip = (self.dir / 'clip' / 'clip.mp4').is_file()
        self.programmes = []  # [(name, key, part, layers)]
        self.notes = []

    def programme_for(self, label, part, offset):
        notes = []
        layers = programme_layers(part, self.has_clip, notes, offset)
        key = programme_key(part, layers)
        same_label = [n for n, k, _, _ in self.programmes if n == label or re.fullmatch(re.escape(label) + r' \d+', n)]
        for n, k, _, _ in self.programmes:
            if k == key and n in same_label:
                return n
        self.notes.extend(notes)
        taken = {n for n, _, _, _ in self.programmes}
        name, i = label, 1
        while name in taken:
            i += 1
            name = f'{label} {i}'
        self.programmes.append((name, key, part, layers))
        return name

    def xml(self):
        lines = ['<?xml version="1.0" encoding="UTF-8"?>',
                 f'<!-- {self.name}: programmes of the scenography (tontonOSC). Converted from structure.xml',
                 '     by tools/convert_structures.py, see programme.h for the format. -->']
        root = f'<programmes mapping="{self.mapping}">' if self.mapping else '<programmes>'
        lines.append(root)
        if self.groups is not None and len(self.groups):
            lines.append('    <groups>')
            for g in self.groups.findall('group'):
                lines.append(f'        <group{attributes(g.attrib)}/>')
            lines.append('    </groups>')
        for name, (extend, _), part, layers in self.programmes:
            head = f'    <programme name="{escape(name)}"' + (' extend="1"' if extend else '')
            if not layers:
                lines.append(head + '/>')
                continue
            lines.append(head + '>')
            for layer in layers:
                lines.append(f'        <layer{attributes(layer)}/>')
            lines.append('    </programme>')
        lines.append('</programmes>')
        return '\n'.join(lines) + '\n'


ORDER = ['type', 'name', 'file', 'files', 'from', 'fps', 'fit', 'size', 'reaffect', 'motion', 'amount',
         'outline', 'blend', 'screens', 'start', 'end', 'zap']


def escape(text):
    return text.replace('&', '&amp;').replace('"', '&quot;').replace('<', '&lt;')


def attributes(attrs):
    keys = sorted(attrs, key=lambda k: (ORDER.index(k) if k in ORDER else len(ORDER), k))
    return ''.join(f' {k}="{escape(attrs[k])}"' for k in keys)


def add_header_value(src, const, value, song):
    """Adds Sceno: 'value' to the header of a part const (or the object of a derived const)."""
    m = re.search(r"^const\s+" + re.escape(const) + r"\s*=\s*part\(", src, re.M)
    entry = f"Sceno: '{value}'"
    if m:
        args, close = top_level_args(src, m.end() - 1)
        if len(args) >= 3 and src[args[2][0]:args[2][1]].strip().startswith('{'):
            obj_start = src.index('{', args[2][0])
            obj_end = matching(src, obj_start, '{', '}')
            inner = src[obj_start + 1:obj_end].strip()
            new = '{ ' + (inner.rstrip(',') + ', ' if inner else '') + entry + ' }'
            return src[:obj_start] + new + src[obj_end + 1:]
        if len(args) >= 3:
            return src[:args[2][0]] + ' { ' + entry + ' },' + src[args[2][0]:]
        return src[:close] + ', { ' + entry + ' }' + src[close:]
    m = re.search(r"^const\s+" + re.escape(const) + r"\s*=\s*\w+\.programs\(\s*\{", src, re.M)
    if m:
        obj_start = m.end() - 1
        obj_end = matching(src, obj_start, '{', '}')
        inner = src[obj_start + 1:obj_end].strip()
        new = '{ ' + (inner.rstrip(',') + ', ' if inner else '') + entry + ' }'
        return src[:obj_start] + new + src[obj_end + 1:]
    raise ValueError(f'{song}: declaration of {const} not found')


def align(labels, lengths, descs, part_lengths):
    """passage -> (songpart, 0): same label and length first, then in the blocks between, the same length
    in order, then the same label in order."""
    pairs = {}
    a_keys = list(zip(labels, lengths))
    b_keys = list(zip(descs, part_lengths))
    matcher = difflib.SequenceMatcher(None, a_keys, b_keys, autojunk=False)
    blocks = matcher.get_matching_blocks()
    a_prev = b_prev = 0
    for block in blocks:
        a_gap = list(range(a_prev, block.a))
        b_gap = list(range(b_prev, block.b))
        for key in (lambda i, j: lengths[i] == part_lengths[j], lambda i, j: labels[i] == descs[j]):
            cursor = 0
            for i in a_gap:
                if i in pairs:
                    continue
                for k in range(cursor, len(b_gap)):
                    j = b_gap[k]
                    if j not in {v for v, _ in pairs.values()} and key(i, j):
                        pairs[i] = (j, 0.0)
                        cursor = k + 1
                        break
        for k in range(block.size):
            pairs[block.a + k] = (block.b + k, 0.0)
        a_prev, b_prev = block.a + block.size, block.b + block.size
    return pairs


def convert_song(path, old_dir, songs_dir, folders, report):
    song = TlmSong(path)
    stem = path.stem
    folder_name = folder_of(stem, songs_dir)
    if folder_name is None or not (songs_dir / folder_name / 'structure.xml').is_file():
        report.append(f'{stem}: no structure in {songs_dir}, no Sceno')
        return None
    if folder_name not in folders:
        folders[folder_name] = Folder(folder_name, songs_dir)
    folder = folders[folder_name]

    old = TlmSong(old_dir / path.name)
    old_labels = [norm(old.label(c) or '?') for _, _, c in old.passages]
    if [c for _, _, c in old.passages] != [c for _, _, c in song.passages]:
        raise ValueError(f'{stem}: song(...) differs from the copy in {old_dir}')
    descs = [norm(p.desc) for p in folder.parts]

    # passage -> (songpart, beats into it)
    pairs = {}
    starts, beat = [], 0.0
    for _, _, const in song.passages:
        starts.append(beat)
        beat += song.beats(const)
    total = sum(p.length for p in folder.parts)
    if abs(beat - total) < 1e-6:
        how = 'by position'
        for i, start in enumerate(starts):
            j = max(k for k, p in enumerate(folder.parts) if p.start <= start + 1e-6)
            pairs[i] = (j, start - folder.parts[j].start)
    else:
        how = f'by labels ({fmt(beat)} beats in tlm, {fmt(total)} in the structure)'
        lengths = [song.beats(c) for _, _, c in song.passages]
        pairs.update(align(old_labels, lengths, descs, [p.length for p in folder.parts]))
    unmatched = [f'{i + 1}:{old_labels[i]}' for i in range(len(old_labels)) if i not in pairs]
    used = {j for j, _ in pairs.values()}
    unused = [f'{j + 1}:{descs[j]}' for j in range(len(descs)) if j not in used]
    line = f'{stem} -> {folder_name}: {len(pairs)}/{len(old_labels)} passages matched {how}'
    if unmatched:
        line += f'; passages without songpart (no Sceno): {", ".join(unmatched)}'
    if unused:
        line += f'; songparts not shown: {", ".join(unused)}'
    report.append(line)

    # the programme of each passage, then the header of each const and the copies
    programme_of = {}
    for i, (_, _, const) in enumerate(song.passages):
        if i in pairs:
            j, offset = pairs[i]
            label = norm(song.label(const) or const)
            programme_of[i] = folder.programme_for(label, folder.parts[j], offset)
            at = f' +{fmt(offset)}' if offset else ''
            report.append(f'    {i + 1:2}. {const:<12} {fmt(song.beats(const)):>5} beats -> {folder_name}/{programme_of[i]}'
                          f'  (songpart {j + 1} "{descs[j]}"{at}, {fmt(folder.parts[j].length)} beats)')

    src = song.src
    header = {}  # const -> programme of its header
    copies = []  # (passage index, new const, source const, programme)
    for i, (_, _, const) in enumerate(song.passages):
        if i not in programme_of:
            continue
        name = programme_of[i]
        if const not in header:
            header[const] = name
        elif header[const] != name:
            copy = f'{const}_{len([c for c in copies if c[2] == const]) + 2}'
            while re.search(r'\b' + copy + r'\b', src):
                copy += '_'
            copies.append((i, copy, const, name))

    # edits from the end of the source: the passages first (they come after the declarations)
    for i, copy, const, name in sorted(copies, reverse=True):
        a, b, _ = song.passages[i]
        src = src[:a] + copy + src[b:]
    if copies:
        m = re.search(r"^song\(", src, re.M)
        decls = '// Scéno : le même passage, un autre programme de Stage Mapper.\n' + ''.join(
            f"const {copy} = {const}.programs({{ Sceno: '{folder_name}/{name}' }})\n" for _, copy, const, name in copies)
        src = src[:m.start()] + decls + '\n' + src[m.start():]
    for const, name in header.items():
        src = add_header_value(src, const, f'{folder_name}/{name}', stem)
    return src


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--songs', type=Path, required=True, help='the songs/ folder of Stage Mapper')
    parser.add_argument('--tlm', type=Path, required=True, help='the data/ folder of tlm (setlist.toml, strudel/)')
    parser.add_argument('--old-labels', type=Path, required=True, help='copy of strudel/ before the labels were renamed')
    parser.add_argument('--apply', action='store_true')
    args = parser.parse_args()

    setlist = re.findall(r'"([^"]+)"', (args.tlm / 'setlist.toml').read_text().split('songs', 1)[1])
    folders, report, sources = {}, [], {}
    for stem in setlist:
        path = args.tlm / 'strudel' / f'{stem}.js'
        if 'Sceno' in path.read_text():
            report.append(f'{stem}: already has Sceno headers, skipped')
            continue
        src = convert_song(path, args.old_labels, args.songs, folders, report)
        if src is not None:
            sources[path] = src

    print('\n'.join(report))
    for folder in folders.values():
        print(f'\n{folder.dir}/programmes.xml: {len(folder.programmes)} programmes')
        for note in folder.notes:
            print(f'    note: {note}')
        if (folder.dir / 'programmes.xml').exists():
            print('    exists already: not rewritten')
    if not args.apply:
        print('\n(dry run: --apply to write)')
        return
    for folder in folders.values():
        target = folder.dir / 'programmes.xml'
        if not target.exists():
            target.write_text(folder.xml())
    for path, src in sources.items():
        path.write_text(src)
    print('\nwritten')


if __name__ == '__main__':
    sys.exit(main())
