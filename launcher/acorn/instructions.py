"""A title's instructions, read from its own disk when its page is opened (nothing is kept: the text is the publishers').

Two sources: text files called INSTR, README and the like, and what the BASIC programs print: many games explain
themselves in a loader or an instruction program. Only what looks like sentences is used, and only when it clearly belongs to the title:
from the program that starts it (and those this one chains), from a text that names it near its start, or from a disk with one title.
"""
import re

from . import mmb

TEXT_NAME = re.compile(r"INST|README|READ_ME|HELP|DOC|NOTES|RULES|INFO|MANUAL", re.I)
PRINT, CHAIN, DATA, LOAD = 0xF1, 0xD7, 0xDC, 0xC8
LIMIT = 6000


def key(s):
    return re.sub(r"[^a-z0-9]", "", re.sub(r"\bthe\b|\band\b", "", s.lower().replace("&", " and ")))


def basic_lines(data):
    p = 0
    while p + 3 < len(data) and data[p] == 13 and data[p + 1] < 0x80 and data[p + 3] >= 4:
        yield data[p + 4:p + data[p + 3]]
        p += data[p + 3]


def wordy(s):
    """Real words, not graphics or data: mostly letters and spaces, with words of a usual length."""
    letters = sum(c.isalpha() or c == " " for c in s)
    words = re.findall(r"[A-Za-z']{2,12}", s)
    return bool(words) and letters > 0.75 * len(s) and len("".join(words)) > 0.6 * len(s.replace(" ", ""))


# what instructions talk about, and what a game only says while it is played (in an adventure that gives things away)
ABOUT = [re.compile(x, re.I) for x in (
    r"\b(aim|object|objective) (of|is)\b", r"\binstructions\b", r"\bkeys?\b|\bjoysticks?\b|\bcursor\b", r"\byou (must|have to|control|command|play|score|move|can|need|will|should)\b",
    r"\byou are (a|an|the|in|on|given|required|to)\b", r"\bpoints\b|\bbonus\b", r"\bto (move|fire|steer|turn|jump|stop|shoot)\b|\b(up|left) .{0,20}\b(down|right)\b",
    r"\b(mission|task|quest)\b", r"\b(this|the) (game|program)\b", r"\bplayers?\b", r"\bavoid|\bcollect|\bdestroy|\bescape from")]
DURING = re.compile(r"\bI (see|am|can't|don't)\b|\b(nothing happens|you (can't|cannot|see|found|died|fell|have (been|failed|won|lost|run|no))|not enough|too dark|another g(ame|o)|"
                    r"well done|congratulations|exits|game over|your score|what next|are dead|is (locked|closed|open|here))\b", re.I)


def printed(data):
    """The instructions a BASIC program prints, in paragraphs: those runs of neighbouring sentences that read like some."""
    runs, quiet = [[]], 0
    for line in basic_lines(data):
        found = []
        if line[:1] != b"\xf4" and (PRINT in line or DATA in line or b'("' in line):       # F4: REM
            for m in re.finditer(rb'"([^"]*)"', line):
                s = re.sub(r"\s+", " ", "".join(chr(c) if 32 <= c < 127 else " " for c in m[1])).strip()
                if len(s) >= 3 and wordy(s):
                    found.append(s)
        quiet = 0 if found else quiet + 1
        if quiet > 4 and runs[-1]:
            runs.append([])
        runs[-1] += [s for s in found if s not in runs[-1]]
    return "\n\n".join(join(r) for r in runs if explains(r))


def explains(run):
    text = " ".join(run)
    return len(run) >= 3 and len(text) / len(run) >= 18 and sum(bool(x.search(text)) for x in ABOUT) >= 3 \
        and len(DURING.findall(text)) <= len(text) / 400


def join(lines):
    """Screen lines to paragraphs: a line goes on in the next unless it ends a sentence or is short."""
    text = ""
    for s in lines:
        ended = not text or text[-1] in ".!?:" or len(text.rsplit("\n", 1)[-1]) < 24
        text += ("\n" if text and ended else " " if text else "") + s
    return text


def plain(data):
    """A text file, without printer commands and underlining; None when it isn't text."""
    if not data or sum(32 <= c < 127 or c in (9, 10, 13) for c in data) < 0.97 * len(data):
        return None
    lines = [re.sub(r"\s+", " ", x).strip() for x in re.split(r"\r\n|\n\r|\r|\n", data.decode("latin-1"))]
    out, para = [], []
    for s in lines + [""]:
        s = re.sub(r"[-=_*]{4,}", "", s).strip()
        if s:
            para.append(s)
        elif para:
            out.append(join(para))
            para = []
    return "\n\n".join(out)


def sentences(text):
    """Enough of it to be worth showing."""
    return len(re.findall(r"\b[a-z]{2,}\b", text, re.I)) >= 25 and len(re.findall(r"\b(?:the|you|to|your|of|and|is|are)\b", text, re.I)) >= 4


def part(text, title, others):
    """One game's part of a text about several: from the line that is its name to the line that is another's."""
    heads = [(m.start(), key(m[0])) for m in re.finditer(r"^.{3,50}$", text, re.M)]
    mine = next((at for at, k in heads if k == key(title)), None)
    names = {key(o) for o in others} - {key(title)}
    if mine is None:
        return None if any(k in names for _, k in heads) else text
    end = next((at for at, k in heads if at > mine and k in names), len(text))
    return text[mine:end].strip()


def find(path, disks, title, others):
    """path: the collection, or a function (disk number, file name) -> bytes.
    The text for a title, or "". disks: its own and the other side; others: the titles that share them."""
    read = path if callable(path) else lambda n, name: mmb.read_file(path, n, name)
    texts, seen = [], set()
    own = key(title["title"])

    def add(text):
        if text and sentences(text) and text not in texts:
            texts.append(text)

    files = {(d["n"], f["name"]): f for d in disks for f in d["files"]}

    def follow(n, name, depth):
        f = files.get((n, name))
        if f is None or (n, name) in seen or not f["basic"] or f["size"] > 40000:
            return
        seen.add((n, name))
        data = read(n, name)
        add(printed(data))
        if depth:
            for line in basic_lines(data):
                for m in re.finditer(rb'(?:\xd7|CHAIN|CH\.)\s*"([^"]+)"', line):
                    want = m[1].decode("latin-1").strip().split(":")[-1]
                    want = re.sub(r"^\d\.", "", want).upper()
                    for (dn, x) in list(files):
                        if x.upper() in (want, "$." + want):
                            follow(dn, x, depth - 1)

    if title["program"]:
        follow(title["disk"], title["program"], 3)
    for (n, name), f in files.items():
        if (n, name) in seen or f["size"] > 40000:
            continue
        named = TEXT_NAME.search(name)
        if not named and not f["basic"]:
            continue
        data = read(n, name)
        text = printed(data) if f["basic"] else plain(data)
        if not text or not sentences(text):
            continue
        if named and others:
            text = part(text, title["title"], others)
        if text and ((named and not others) or (len(own) >= 5 and own in key(text[:200]))):
            add(text)
    return "\n\n".join(texts)[:LIMIT]
