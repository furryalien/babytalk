#!/usr/bin/env python3
"""Build Scribe's word language model (.slm) from an ARPA n-gram model.

    python3 mklm.py 3-gram.pruned.3e-7.arpa.gz english.slm [--words 80000] [--bigrams 300000]

Keeps the most likely --words words and the --bigrams word pairs that add the most over the
backed-off unigram estimate, weighted by how often the pair occurs. Trigrams are dropped. The file is read in place (mapped from
flash on the board), so everything is fixed-size little-endian arrays:

    header  "SLM1", u32 n_words, u32 n_bigrams, u32 reserved
    u32     word_off[n_words + 1]         byte offsets into the text blob
    char    text[...]                     the words, lowercase, sorted (bytewise), no separators
    (pad to 4)
    i16     uni[n_words]                  log10 P(w) * 1024
    i16     bo[n_words + 1]               log10 backoff(w) * 1024; [n_words] is <s>
    u32     bi_off[n_words + 2]           bigram rows: word ids 0..n_words-1, then <s>
    u32     bi_w[n_bigrams]               second word id, sorted within a row; n_words = </s>
    i16     bi_lp[n_bigrams]              log10 P(w2 | w1) * 1024
    i16     end_uni                       log10 P(</s>) * 1024
    i16     unk                           log10 P(<unk>) * 1024
"""
import argparse
import gzip
import heapq
import struct
import sys

Q = 1024.0


def read_arpa(path):
    op = gzip.open if path.endswith(".gz") else open
    uni, bi = {}, []
    section = None
    with op(path, "rt", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line:
                continue
            if line.startswith("\\"):
                section = line
                if section == "\\3-grams:" or section == "\\end\\":
                    break
                continue
            if section == "\\1-grams:":
                p = line.split("\t")
                uni[p[1].lower()] = (float(p[0]), float(p[2]) if len(p) > 2 else 0.0)
            elif section == "\\2-grams:":
                p = line.split("\t")
                w1, w2 = p[1].lower().split(" ")
                bi.append((w1, w2, float(p[0])))
    return uni, bi


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("arpa")
    ap.add_argument("out")
    ap.add_argument("--words", type=int, default=80000)
    ap.add_argument("--bigrams", type=int, default=300000)
    a = ap.parse_args()

    uni, bi = read_arpa(a.arpa)
    print(f"read {len(uni)} words, {len(bi)} bigrams", file=sys.stderr)
    special = {"<s>", "</s>", "<unk>"}
    words = [w for w in uni if w not in special and all(c.isalpha() and c.isascii() or c == "'" for c in w)]
    words = heapq.nlargest(a.words, words, key=lambda w: uni[w][0])
    words.sort(key=lambda w: w.encode())
    wid = {w: i for i, w in enumerate(words)}
    n = len(words)
    BOS, EOS = n, n  # row id of <s>; column id of </s>

    # bigrams worth keeping: P(w2|w1) much better than backoff(w1) * P(w2)
    cand = []
    for w1, w2, lp in bi:
        r = BOS if w1 == "<s>" else wid.get(w1)
        c = EOS if w2 == "</s>" else wid.get(w2)
        if r is None or c is None:
            continue
        bo = uni[w1][1]
        base = bo + uni[w2][0]
        # expected gain: how often the pair occurs times how much it beats the backoff
        p1 = -1.3 if w1 == "<s>" else uni[w1][0]
        cand.append(((lp - base) * 10 ** (p1 + lp), r, c, lp))
    keep = heapq.nlargest(a.bigrams, cand)
    keep.sort(key=lambda x: (x[1], x[2]))
    print(f"kept {n} words, {len(keep)} of {len(cand)} bigrams", file=sys.stderr)

    q = lambda x: max(-32768, min(32767, round(x * Q)))
    text = b"".join(w.encode() for w in words)
    off, o = [], 0
    for w in words:
        off.append(o)
        o += len(w.encode())
    off.append(o)
    rows = [0] * (n + 2)
    for _, r, _, _ in keep:
        rows[r + 1] += 1
    for i in range(1, n + 2):
        rows[i] += rows[i - 1]

    out = bytearray()
    out += b"SLM1" + struct.pack("<III", n, len(keep), 0)
    out += struct.pack(f"<{n + 1}I", *off)
    out += text
    out += b"\0" * (-len(out) % 4)
    out += struct.pack(f"<{n}h", *(q(uni[w][0]) for w in words))
    out += struct.pack(f"<{n + 1}h", *([q(uni[w][1]) for w in words] + [q(uni["<s>"][1])]))
    out += b"\0" * (-len(out) % 4)
    out += struct.pack(f"<{n + 2}I", *rows)
    out += struct.pack(f"<{len(keep)}I", *(c for _, _, c, _ in keep))
    out += struct.pack(f"<{len(keep)}h", *(q(lp) for _, _, _, lp in keep))
    out += struct.pack("<hh", q(uni["</s>"][0]), q(uni.get("<unk>", (-7.0, 0))[0]))
    with open(a.out, "wb") as f:
        f.write(out)
    print(f"wrote {a.out}: {len(out)} bytes", file=sys.stderr)


if __name__ == "__main__":
    main()
