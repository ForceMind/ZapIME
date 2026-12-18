# SPDX-License-Identifier: GPL-3.0-only
"""Compile small first-frame lookups from the locked Windows pinyin dictionary."""
from collections import Counter, defaultdict
from pathlib import Path
import json
import re
import sqlite3
import sys

from fetch_resources import resource_entries, valid


def pair(word):
    return (ord(word[0]) << 16) | ord(word[1])


def vocabulary(model):
    entry = resource_entries(True)[Path("Ranking") / model.name]
    if not valid(model, entry):
        raise ValueError("unverified keyboard model")
    with model.open("rb") as stream:
        header = json.loads(stream.read(int.from_bytes(stream.read(8), "little")))
    return {token: i for i, token in enumerate(json.loads(header["__metadata__"]["vocab"]))}


def tables(path):
    ranks = vocabulary(path.parent / "Ranking" / "sentence-model.safetensors")
    if not valid(path, resource_entries()[Path("msime-pinyin.db")]):
        raise ValueError("unverified pinyin dictionary")
    groups = defaultdict(dict)
    support = Counter()
    interior = set()
    phrases = set()
    han = re.compile(r"[\u3400-\u9fff]+")
    db = sqlite3.connect(path.resolve().as_uri() + "?mode=ro&immutable=1", uri=True)
    try:
        for (table,) in db.execute("SELECT name FROM sqlite_master WHERE type='table'"):
            if not re.fullmatch("tbl_(?:[2-9]|others)_[a-z]", table):
                continue
            for code, word, weight in db.execute(f'SELECT key,value,weight FROM "{table}"'):
                if not han.fullmatch(word):
                    continue
                if len(word) == 2:
                    groups[code][word] = max(weight, groups[code].get(word, 0))
                elif len(word) > 2:
                    phrases.add(word)
    finally:
        db.close()
    for phrase in phrases:
        interior.update(phrase[i:i+2] for i in range(1, len(phrase)-2))
        support.update({phrase[i:i+2] for i in range(len(phrase)-1)})
    # Only demote a dictionary leader absent from all longer expressions,
    # and only in favour of a competitive, independently attested spelling.
    # The keyboard vocabulary order is a weak character commonness proxy.
    # Neither it nor a single coincidental occurrence can override a word.
    replacements = set()
    ambiguous = set()
    for group in groups.values():
        if len(group) < 2:
            continue
        top = max(group, key=lambda w: (group[w], w))
        if support[top] or group[top] <= 0 or any(c not in ranks for c in top):
            continue
        for word, weight in group.items():
            if (weight * 2 >= group[top] and support[word] >= 3 and word in interior
                    and all(c in ranks and ranks[c] < ranks[t] for c, t in zip(word, top))
                    and 4 * ranks[word[0]] * ranks[word[1]] <= ranks[top[0]] * ranks[top[1]]):
                ambiguous.update(group)
                replacements.add((pair(top) << 32) | pair(word))
    # Exact 2+2 collocations are stronger evidence than the isolated-word prior.
    contexts = {(pair(p[:2]) << 32) | pair(p[2:]) for p in phrases
                if len(p) == 4 and p[2:] in ambiguous and p[:2] in support}
    return replacements, contexts


if __name__ == "__main__":
    fallback, contexts = tables(Path(sys.argv[1]))
    print("First frame: verified dictionary,", len(fallback), "alternatives,", len(contexts), "contexts")
    with Path(sys.argv[2]).open("w", encoding="ascii") as out:
        for name, values in (("alternatives", fallback), ("contexts", contexts)):
            if not values:
                raise ValueError("empty first-frame index")
            out.write(f"inline constexpr uint64_t {name}[] = {{\n")
            for value in sorted(values):
                out.write(f"0x{value:016x}ULL,\n")
            out.write("};\n")
