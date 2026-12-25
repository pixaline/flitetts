#!/usr/bin/env python3
"""Makes .voice8 files for FliteVoice from Flite's English voices, .flitevox files:

    ./make_voice8.py cmu_us_slt.flitevox ... existing_folder

It needs Python 3 and nothing else, and a few seconds for each voice.

Of the models in a .flitevox (most have three, whose results Flite averages) it keeps the
first, in 8 bits. It adds Flite's English dictionary and spelling rules, which the engine
doesn't have: from cmulex/ beside this file, and from the engine's own Flite.
The result is made for speaking from the file on a device with little memory: what is used
together lies together. Everything is little endian, and every part starts at a multiple
of 4. The reader is flite_src/src/cg/cst_cg_voice.c.
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CMULEX = os.path.join(HERE, "cmulex")
CMULEX_ENGINE = os.path.join(HERE, "..", "flite_src", "lang", "cmulex")

FLITEVOX = b"CMU_FLITE_CG_VOXDATA-v2.0\0"
CHANNELS = 114                # numbers of a row in a .flitevox, unless they are in a table
TABLE_ROW = 41
INT, FLOAT, STRING = 1, 3, 5  # Flite's types of values

MAGIC = (0x54494c46, 0x3856)  # FLIT, V8
VERSION = 2
ROW = 106                     # numbers of a row in a .voice8, a byte each
PAGE = 2048                   # bytes of the dictionary that are read for a word
IS, IS_NUMBER, LESS, GREATER, LEAF = 0, 1, 2, 3, 255  # what a node asks
SEGMENT, STATE, FRAME, NUMBER = 0, 1, 2, 3            # how long an answer holds

# In the order of cg_frame_feats in cst_cg.c. The first nine are numbers.
FRAME_FEATS = [
    b"lisp_cg_state_index", b"lisp_cg_state_rindex", b"lisp_cg_state_place",
    b"lisp_cg_phone_index", b"lisp_cg_phone_rindex", b"lisp_cg_phone_place",
    b"lisp_cg_position_in_phrase", b"lisp_cg_position_in_phrasep", b"lisp_cg_position_in_sentence",
    b"lisp_cg_state_pos", b"name", b"n.name", b"p.name"]
NUMBER_FEATS = 9


class BadVoice(Exception):
    pass


def need(ok, what):
    if not ok:
        raise BadVoice(what)


def to_bits(number):
    return struct.unpack("<I", struct.pack("<f", number))[0]


def single(number):
    """As the engine would have it: the nearest 32 bit float."""
    return struct.unpack("<f", struct.pack("<f", number))[0]


# ---------------------------------------------------------------- reading .flitevox


class Reader:
    def __init__(self, data):
        need(data.startswith(FLITEVOX), "not a .flitevox file of version 2.0")
        self.data = data
        self.at = len(FLITEVOX)
        self.order = "<" if data[self.at:self.at + 4] == b"\1\0\0\0" else ">"
        self.skip(4)

    def skip(self, count):
        need(0 <= count <= len(self.data) - self.at, "the file is broken or cut off")
        self.at += count
        return self.at - count

    def get(self, kind):
        return struct.unpack_from(self.order + kind, self.data, self.skip(struct.calcsize("=" + kind)))

    def int(self):
        return self.get("i")[0]

    def bits(self):
        return self.get("I")[0]

    def float(self):
        return self.get("f")[0]

    def text(self):
        size = self.int()
        start = self.skip(size)
        return self.data[start:start + size].split(b"\0")[0]

    def numbers(self, kind, size):
        """An array, after its size in bytes."""
        return self.get("%d%s" % (self.int() // size, kind))


class Questions:
    """What the trees of a voice ask: features, and the texts they are compared with."""

    def __init__(self):
        self.feats = []
        self.strings = []

    def string(self, text):
        if text not in self.strings:
            self.strings.append(text)
        return self.strings.index(text)

    def feat(self, path, of_frames):
        feat = (STATE, 0, path)
        if of_frames:
            if path.startswith(b"R:mcep_link.parent."):
                feat = (STATE, 0, path[len(b"R:mcep_link.parent."):])
            else:
                need(path in FRAME_FEATS, "unknown question %s" % path.decode("latin-1"))
                which = FRAME_FEATS.index(path)
                feat = (NUMBER if which < NUMBER_FEATS else FRAME, which, b"")
        if feat[0] == STATE and feat[2].startswith(b"R:segstate.parent."):
            feat = (SEGMENT, 0, feat[2][len(b"R:segstate.parent."):])
        if feat not in self.feats:
            self.feats.append(feat)
            need(len(self.feats) <= 256, "too many questions")
        return self.feats.index(feat)


def read_tree(r, questions, of_frames, rows):
    """Nodes: [feature, question, node for "no", value]. rows: the leaves are numbers of rows.
    The node for "yes" is the next one."""
    nodes = []
    for i in range(r.int()):
        feat, asked, no, kind = r.get("BBHh")
        need(asked in (IS, LESS, GREATER, LEAF), "a question of a kind that no known voice has")
        if kind == STRING:
            text = r.text()
            value = questions.string(text)
            if asked in (LESS, GREATER):
                value = to_bits(float(text))
        elif kind == FLOAT:
            value = r.bits()
            if asked == LEAF and rows:
                value = int(struct.unpack("<f", struct.pack("<I", value))[0])
        else:
            value = r.int()
            if asked != LEAF or not rows:
                value = to_bits(value)
        if asked == IS and kind != STRING:
            asked = IS_NUMBER
        nodes.append([feat, asked, no, value])
    feats = [questions.feat(r.text(), of_frames) for i in range(r.int())]
    # All nodes that can be reached lie together, so the last one tells the size
    last = i = 0
    while i <= last:
        need(i < len(nodes), "a broken tree")
        feat, asked, no, value = nodes[i]
        if asked != LEAF:
            need(feat < len(feats), "a broken tree")
            nodes[i][0] = feats[feat]
            last = max(last, i + 1, no)
        i += 1
    return nodes[:last + 1]


def read_trees(r, questions, rows):
    return [read_tree(r, questions, True, rows) for i in range(r.int())]


def read_rows(r):
    """The rows of a model, as 16 bit numbers in the order of the file."""
    need(r.int() == CHANNELS, "rows of another kind")
    r.int()
    count = r.int()
    size = r.int() if count else 0
    need(size in (0, CHANNELS * 2, TABLE_ROW * 2), "rows of another kind")
    start = r.skip(count * (size + 4) - 4 if count else 0)
    return [r.data[start + i * (size + 4):start + i * (size + 4) + size] for i in range(count)]


def pick(row):
    """The numbers of a row that are used, from the 114 of the file."""
    return row[2:102] + row[102:112:2] + row[112:113]


def eight_bits(r, rows, low, high_minus_low):
    """Keeps the upper halves. A byte stands for the middle of what became the same number."""
    high = 1 if r.order == "<" else 0
    ranges = []
    for least, size in zip(pick(low), pick(high_minus_low)):
        step = single(size / 65535.0)
        ranges += [single(least + 128 * step), 256 * step]
    return ranges, [pick(row[high::2]) for row in rows]


def eight_bits_from_table(r, rows, table):
    """Here a byte of a row is the number of a value in a table, one for each column.
    The values become evenly spaced steps from the least to the greatest."""
    high, low = (1, 0) if r.order == "<" else (0, 1)
    columns = [None] * ROW    # (which byte of a row, its values), None if it is always 0
    for i in range(25):       # the timbre: means and deviations
        columns[i * 2] = (i * 2 + high, table[2 + i * 2])
        columns[i * 2 + 1] = (i * 2 + low, table[2 + i * 2 + 1])
    for i in range(12):       # its slopes: only the deviations
        columns[51 + i * 4] = ((25 + i) * 2 + high, table[53 + i * 4])
        columns[53 + i * 4] = ((25 + i) * 2 + low, table[55 + i * 4])
    for i in range(7):        # the last deviation, the five bands and how voiced it is
        columns[99 + i] = ((37 + i // 2) * 2 + (low if i % 2 else high), table[(101, 102, 104, 106, 108, 110, 112)[i]])
    ranges = []
    out = []
    for column in columns:
        if column is None:
            ranges += [0.0, 0.0]
            out.append(bytes(len(rows)))
            continue
        used = bytes(row[column[0]] for row in rows)
        values = column[1] or [0.0] * 256
        least = min(values[n] for n in set(used))
        step = single(single(max(values[n] for n in set(used)) - least) / 255)
        ranges += [least, step]
        steps = bytearray(256)
        for n in set(used):
            if step > 0:
                steps[n] = max(0, min(255, int(single(single(single(values[n] - least) / step) + 0.5))))
        out.append(used.translate(steps))
    return ranges, [bytes(row) for row in zip(*out)]


def read_voice(path):
    """What a .voice8 has of a .flitevox. The file is read from start to end, in its order.
    Floats are kept as raw words where they don't change."""
    with open(path, "rb") as f:
        r = Reader(f.read())
    info = {}
    name = b""
    while name != b"end_of_features":
        name = r.text()
        info[name] = r.text()
    num_f0, num_param, num_dur = (
        int(info.get(name, 1)) for name in (b"num_f0_models", b"num_param_models", b"num_dur_models"))
    shape = int(info.get(b"model_shape", 1))
    need(shape in (1, 3), "the shape %d of its models isn't known" % shape)

    language = info.get(b"language", b"eng")
    need(language == b"eng", "it speaks another language than English: %s" % language.decode("latin-1"))

    voice = {"texts": [r.text(), language, info.get(b"copyright", b"")]}
    types = [r.text() for i in range(r.int())]
    r.int()                   # the same number once more
    sample_rate, f0_mean, f0_deviation = r.get("3I")

    questions = Questions()
    pitch = [read_trees(r, questions if i == 0 else Questions(), False) for i in range(num_f0)][0]
    timbre = [read_trees(r, questions if i == 0 else Questions(), True) for i in range(num_param)][0]
    need(len(pitch) >= len(types) and len(timbre) >= len(types), "trees are missing")
    voice["trees"] = list(zip(pitch, timbre))[:len(types)]
    need(r.int() == 0, "it makes its melody in a way that isn't supported (spamf0)")
    rows = [read_rows(r) for i in range(num_param)][0]
    need(rows, "it has no rows")
    low = r.numbers("f", 4)
    high_minus_low = r.numbers("f", 4)
    if shape == 3:
        tables = [[r.numbers("f", 4) for j in range(r.int())] for i in range(num_param)]
        need(len(rows[0]) == TABLE_ROW * 2 and len(tables[0]) >= 113, "rows of another kind")
        voice["ranges"], voice["rows"] = eight_bits_from_table(r, rows, tables[0])
    else:
        need(len(rows[0]) == CHANNELS * 2, "rows of another kind")
        voice["ranges"], voice["rows"] = eight_bits(r, rows, low, high_minus_low)

    frame_advance = r.bits()
    lengths = {}
    for i in range(num_dur):
        stats = [(r.bits(), r.bits(), r.text()[:15]) for j in range(r.int())]
        tree = read_tree(r, questions if i == 0 else Questions(), False, False)
        if i == 0:
            voice["lengths"] = tree
            for mean, deviation, name in reversed(stats):
                lengths[name] = (mean, deviation)
            missing = stats[0][:2]
    voice["types"] = [(name,) + lengths.get(name, missing) for name in types]
    voice["phones"] = []
    for i in range(r.int()):
        states = r.int() - 1
        name = r.text()
        states = [r.text() for j in range(states)]
        voice["phones"].append((name, [types.index(state) if state in types else 0 for state in states]))

    need(r.int(), "its curves aren't smoothed, which isn't supported (do_mlpg)")
    window = r.numbers("I", 4)
    need(r.int() == 3 and len(window) == 3, "its curves are smoothed in another way")
    alpha, beta = r.get("2I")
    r.int()                   # multimodel
    need(r.int(), "it has no bands of noise, which isn't supported (mixed excitation)")
    bands, order = r.get("2i")
    need(bands == 5 and 1 <= order <= 64 and r.int() == bands, "other bands of noise")
    voice["filters"] = [bands, order]
    for i in range(bands):
        voice["filters"] += [to_bits(number) for number in r.numbers("d", 8)[:order]]
    r.int()                   # spamf0 again
    gain = r.bits()
    voice["numbers"] = [sample_rate, f0_mean, f0_deviation, frame_advance, gain, alpha, beta, *window]

    # The engine finds a text by looking in the middle, so they are sorted
    voice["feats"] = questions.feats
    voice["strings"] = sorted(questions.strings)
    moved = [voice["strings"].index(text) for text in questions.strings]
    for tree in [voice["lengths"]] + [tree for both in voice["trees"] for tree in both]:
        for node in tree:
            if node[1] == IS:
                node[3] = moved[node[3]]
    return voice


# ---------------------------------------------------------------- Flite's dictionary


def source(*path):
    with open(os.path.join(*path), encoding="latin-1") as f:
        return f.read()


def read_dictionary():
    """Flite's entries in pages: (first word, bytes). An entry is its sounds backwards, 255,
    a letter for the kind of word, the word, 0; in pieces from two tables of the engine."""
    data = bytes(int(n) for n in re.findall(r"\d+", re.sub(r"/\*.*?\*/", "", source(CMULEX, "cmu_lex_data_raw"))))
    table = [""] + re.findall(r'^\s*"((?:[^"\\]|\\.)*)"', source(CMULEX_ENGINE, "cmu_lex_entries_huff_table"), re.M)
    pages = []
    page = b""
    previous = first = ""
    for entry in data.split(b"\0")[:-1]:
        word = "".join(table[n] for n in entry[entry.index(255) + 1:])[1:]
        entry += b"\0"
        if word < previous:
            raise SystemExit("The dictionary isn't sorted: %s, %s" % (previous, word))
        if word != previous and len(page) + len(entry) >= PAGE:
            pages.append((first, b"\0" + page))
            page = b""
        if not page:
            first = word
        page += entry
        previous = word
    pages.append((first, b"\0" + page))
    return pages


def read_rules():
    """Six bytes each: which letter, what it is compared with, the rules for yes and no."""
    states = {name: (int(low, 16), int(high, 16)) for name, low, high in
              re.findall(r"#define (\w+) (0x\w+),(0x\w+)", source(CMULEX, "cmu_lts_model.h"))}
    text = source(CMULEX, "cmu_lts_model.c")
    text = re.sub(r"/\*.*?\*/", "", text[text.index("cmu_lts_model[]"):])
    out = bytearray()
    for token in re.findall(r"'(?:[^'\\]|\\.)'|\w+", text[text.index("{"):]):
        if token[0] == "'":
            out.append(ord(token[-2]))
        elif token[0].isdigit():
            out.append(int(token, 0))
        else:
            out += bytes(states[token])
    return bytes(out)


# ---------------------------------------------------------------- writing .voice8


class Writer:
    def __init__(self):
        self.out = []

    def word(self, *values):
        self.out.append(struct.pack("<%dI" % len(values), *values))

    def text(self, text):
        self.word(len(text))
        self.out.append(padded(text))

    def bytes(self):
        return b"".join(self.out)


def padded(data):
    return data + bytes(-len(data) % 4)


def tree_bytes(tree):
    return b"".join(struct.pack("<BBHI", *node) for node in tree)


def type_parts(voice):
    """For each type its two trees and its rows. The leaves get the numbers of these rows."""
    for pitch, timbre in voice["trees"]:
        own = {}
        nodes = []
        for feat, asked, no, value in timbre:
            if asked == LEAF:
                value = own.setdefault(value, len(own))
            nodes.append((feat, asked, no, value))
        rows = b"".join(voice["rows"][row] for row in own)
        yield len(pitch), len(timbre), len(own), padded(tree_bytes(pitch) + tree_bytes(nodes) + rows)


def make_words(voice, types, pages, rules, start):
    """What the engine reads when it opens the voice. start: where the other parts begin."""
    w = Writer()
    for text in voice["texts"]:
        w.text(text)
    w.word(*voice["numbers"])
    w.word(*voice["filters"])
    parts = []
    at = start

    def add(part):
        nonlocal at
        parts.append(part)
        at += len(part)
        return at - len(part)

    lengths_at = add(tree_bytes(voice["lengths"]))
    w.word(len(voice["types"]))
    for (name, mean, deviation), (pitch, timbre, rows, part) in zip(voice["types"], types):
        w.text(name)
        w.word(mean, deviation, add(part), pitch, timbre, rows)
    w.word(len(voice["phones"]))
    for name, states in voice["phones"]:
        w.text(name)
        w.word(len(states), *states)
    w.word(len(voice["feats"]))
    for kind, which, path in voice["feats"]:
        w.word(kind, which)
        w.text(path)
    w.word(len(voice["strings"]))
    for text in voice["strings"]:
        w.text(text)
    w.word(*(to_bits(number) for number in voice["ranges"]))
    w.word(lengths_at, len(voice["lengths"]))
    w.word(add(padded(rules)), len(rules))
    w.word(len(pages))
    for first, page in pages:
        w.word(add(padded(page)), len(page))
        w.text(first.encode("latin-1"))
    return w.bytes(), b"".join(parts)


def convert(path, to, pages, rules):
    voice = read_voice(path)
    types = list(type_parts(voice))
    start = 5 * 4 + len(make_words(voice, types, pages, rules, 0)[0])
    words, parts = make_words(voice, types, pages, rules, start)
    size = start + len(parts)
    with open(to, "xb") as f:
        f.write(struct.pack("<5I", *MAGIC, VERSION, start // 4, size) + words + parts)
    print("%s: %d KB, %d of them read at the start" % (to, size // 1024, start // 1024))


def main():
    if len(sys.argv) < 3 or not os.path.isdir(sys.argv[-1]):
        raise SystemExit(__doc__)
    pages = read_dictionary()
    rules = read_rules()
    for path in sys.argv[1:-1]:
        name = os.path.splitext(os.path.basename(path))[0] + ".voice8"
        to = os.path.join(sys.argv[-1], name)
        if os.path.exists(to):
            raise SystemExit("%s exists already" % to)
        try:
            convert(path, to, pages, rules)
        except BadVoice as error:
            raise SystemExit("%s: %s" % (path, error))


if __name__ == "__main__":
    main()
