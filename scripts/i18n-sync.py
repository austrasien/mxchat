#!/usr/bin/env python3
"""Keeps src/i18n/en.json and fr.json in step with the strings the sources translate.

Prints the strings fr.json still lacks; add them to FR below or to fr.json by hand.
"""
import glob, json, os, re, sys

root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")

def strip_comments(code):
    out, i, n = [], 0, len(code)
    while i < n:
        if code.startswith("//", i):
            i = code.find("\n", i)
            if i < 0: break
        elif code.startswith("/*", i):
            j = code.find("*/", i + 2)
            i = n if j < 0 else j + 2
        elif code[i] in "\"'":
            q, j = code[i], i + 1
            while j < n and code[j] != q:
                j += 2 if code[j] == "\\" else 1
            out.append(code[i:j + 1]); i = j + 1
        else:
            out.append(code[i]); i += 1
    return "".join(out)

found = {}
for f in glob.glob(os.path.join(root, "*.qml")) + glob.glob(os.path.join(root, "*.cpp")) + glob.glob(os.path.join(root, "*.h")):
    code = strip_comments(open(f, encoding="utf-8").read())
    for m in re.finditer(r'\b(?:qsTr|tr)\(\s*"((?:[^"\\]|\\.)*)"(\s*,\s*[^,)]*\s*,)?', code):
        text = m.group(1).encode("utf-8").decode("unicode_escape").encode("latin1").decode("utf-8")
        found[text] = found.get(text, False) or bool(m.group(2))

def path(lang): return os.path.join(root, "i18n", lang + ".json")
fr = json.load(open(path("fr"), encoding="utf-8"))
en = {}
for text, counted in sorted(found.items()):
    en[text] = {"one": text, "other": text} if counted or "%Ln" in text or "%n" in text else text
missing = [t for t in en if t not in fr]
fr = {k: v for k, v in fr.items() if k in en}
for name, data in (("en", en), ("fr", fr)):
    with open(path(name), "w", encoding="utf-8") as out:
        json.dump(dict(sorted(data.items())), out, ensure_ascii=False, indent=2)
        out.write("\n")
for t in missing: print(t)
sys.exit(1 if missing else 0)
