#!/usr/bin/env python3
"""Packers for the rare LHA methods -lh2-, -lh3-, -pm1- and -pm2-, which no program at hand writes, and the sample
testdata/archives/lha_rare_methods.lzh made with them. The formats are those of LHa for UNIX (dhuf.c, shuf.c) and of
lhasa (pm1_decoder.c, pm2_decoder.c)."""

from __future__ import annotations

import heapq
import random
import struct
import sys
from pathlib import Path


class Bits:
    def __init__(self) -> None:
        self.text: list[str] = []

    def put(self, value: int, count: int) -> None:
        if count:
            self.text.append(format(value, "0%db" % count))

    def done(self) -> bytes:
        s = "".join(self.text)
        s += "0" * (-len(s) % 8)
        return int(s or "0", 2).to_bytes(len(s) // 8, "big")


class Matcher:
    """The longest match for a position, among the places where the same two bytes stood before."""

    def __init__(self, data: bytes) -> None:
        self.data, self.seen, self.upto = data, {}, 0

    def find(self, i: int, near: int, far: int, most: int) -> tuple[int, int]:
        """(length, distance - 1), the distance - 1 from near to far"""
        while self.upto < i:
            self.seen.setdefault(self.data[self.upto:self.upto + 2], []).append(self.upto)
            self.upto += 1
        best = (0, 0)
        for p in reversed(self.seen.get(self.data[i:i + 2], [])[-60:]):
            back = i - p - 1
            if near <= back <= far:
                n = 0
                while n < most and i + n < len(self.data) and self.data[p + n] == self.data[i + n]:
                    n += 1
                if n > best[0]:
                    best = (n, back)
        return best


def code_lengths(freq: dict[int, int], most: int) -> dict[int, int]:
    f = dict(freq)
    while True:
        heap = [(n, s, (s,)) for s, n in sorted(f.items())]
        heapq.heapify(heap)
        depth, k = dict.fromkeys(f, 0), 1000
        while len(heap) > 1:
            a, b = heapq.heappop(heap), heapq.heappop(heap)
            for s in a[2] + b[2]:
                depth[s] += 1
            heapq.heappush(heap, (a[0] + b[0], k, a[2] + b[2]))
            k += 1
        if max(depth.values()) <= most:
            return depth
        f = {s: (n + 1) // 2 for s, n in f.items()}


def codes_of(lengths: list[int]) -> dict[int, str]:
    out, code, last = {}, 0, 0
    for n, s in sorted((n, s) for s, n in enumerate(lengths) if n):
        code <<= n - last
        out[s], last = format(code, "0%db" % n), n
        code += 1
    return out


# ---- -lh2-

class GrowingTree:
    """Nodes in the order of their frequency. A node that is counted first changes places with the front one of those that
    are as frequent."""

    def __init__(self, leaves: int, growing: bool) -> None:
        self.growing, self.total = growing, 0
        self.freq: list[int] = [1] * leaves
        self.kids: list = [~s for s in range(leaves)][::-1]
        if leaves > 1:
            nodes = [(1, ~s) for s in range(leaves)]            # the lightest first; pairs are taken from this end
            i = 0
            while len(nodes) < 2 * leaves - 1:
                nodes.append((nodes[i][0] + nodes[i + 1][0], i))
                i += 2
            last = len(nodes) - 1
            self.freq = [f for f, _ in nodes][::-1]
            self.kids = [k if k < 0 else last - k for _, k in nodes][::-1]      # the one further back of the two
        self.link()

    def link(self) -> None:
        self.up, self.leaf = [0] * len(self.kids), {}
        for i, k in enumerate(self.kids):
            if k < 0:
                self.leaf[~k] = i
            else:
                self.up[k] = self.up[k - 1] = i

    def code(self, symbol: int) -> str:
        i, out = self.leaf[symbol], []
        while i:
            out.append("0" if self.kids[self.up[i]] == i else "1")
            i = self.up[i]
        return "".join(reversed(out))

    def rebuild(self) -> None:
        end = len(self.freq)
        leaves = [((f + 1) // 2, k) for f, k in zip(self.freq, self.kids) if k < 0]
        nodes: list = [None] * end
        j, i, l = len(leaves) - 1, end - 1, end - 2
        while i >= 0:
            while i >= l:
                nodes[i] = leaves[j]
                i, j = i - 1, j - 1
            f = nodes[l][0] + nodes[l + 1][0]
            k = 0
            while k <= j and f < leaves[k][0]:
                k += 1
            while j >= k:
                nodes[i] = leaves[j]
                i, j = i - 1, j - 1
            nodes[i] = (f, l + 1)
            i, l = i - 1, l - 2
        self.freq, self.kids = [n[0] for n in nodes], [n[1] for n in nodes]
        self.link()

    def count(self, symbol: int) -> None:
        if (self.total if self.growing else self.freq[0]) == 0x8000:
            self.rebuild()
            if self.growing:
                self.total, self.freq[0] = self.freq[0], 0xFFFF
        self.total += 1
        i = self.leaf[symbol]
        while i:
            q = i
            while q > 1 and self.freq[q - 1] == self.freq[i]:
                q -= 1
            if q != i:
                self.kids[i], self.kids[q] = self.kids[q], self.kids[i]
                for n in (i, q):
                    k = self.kids[n]
                    if k < 0:
                        self.leaf[~k] = n
                    else:
                        self.up[k] = self.up[k - 1] = n
            self.freq[q] += 1
            i = self.up[q]
        if not self.growing:
            self.freq[0] += 1

    def grow(self, symbol: int) -> None:
        last = len(self.freq) - 1
        if last == 0:
            old, self.freq[0] = self.freq[0], 0xFFFF
        else:
            old = self.freq[last]
        self.freq += [old, 0]
        self.kids += [self.kids[last], ~symbol]
        self.kids[last] = last + 2
        self.up += [last, last]
        self.leaf[~self.kids[last + 1]], self.leaf[symbol] = last + 1, last + 2
        self.count(symbol)


def pack_lh2(data: bytes, matches: bool = True) -> bytes:
    symbols, places, bits, m, i, grown = GrowingTree(286, False), GrowingTree(1, True), Bits(), Matcher(data), 0, 64
    while i < len(data):
        n, back = m.find(i, 0, min(i, 8192) - 1, 256) if matches else (0, 0)
        s = 253 + n if n >= 3 else data[i]
        bits.text.append(symbols.code(min(s, 285)))
        symbols.count(min(s, 285))
        if s >= 285:
            bits.put(s - 285, 8)
        if n >= 3:
            while i > grown and grown < 8192:
                places.grow(grown // 64)
                grown += 64
            bits.text.append(places.code(back >> 6))
            places.count(back >> 6)
            bits.put(back & 63, 6)
        i += max(n, 1) if n >= 3 else 1
    return bits.done()


# ---- -lh3-

def pack_lh3(data: bytes, block: int = 1500) -> bytes:
    bits, m, tokens, i = Bits(), Matcher(data), [], 0
    while i < len(data):
        n, back = m.find(i, 0, min(i, 8192) - 1, 256)
        tokens.append((253 + n, back) if n >= 3 else (data[i], None))
        i += n if n >= 3 else 1
    fixed = [2] + [4] * 2 + [5] * 3 + [6] * 7 + [7] * 18 + [8] * 47 + [9] * 50
    for at in range(0, len(tokens), block):
        part = tokens[at:at + block]
        count: dict[int, int] = {}
        place: dict[int, int] = {}
        for s, back in part:
            count[min(s, 285)] = count.get(min(s, 285), 0) + 1
            if back is not None:
                place[back >> 6] = place.get(back >> 6, 0) + 1
        bits.put(len(part), 16)
        if len(count) == 1:
            bits.text.append("1000010000" + "10000")            # three lengths of 1: a symbol without a code
            bits.put(next(iter(count)), 9)
            codes = {next(iter(count)): ""}
        else:
            d = code_lengths(count, 16)
            lengths = [d.get(s, 0) for s in range(286)]
            if lengths[:3] == [1, 1, 1]:
                raise ValueError
            for n in lengths:
                bits.text.append("1" + format(n - 1, "04b") if n else "0")
            codes = codes_of(lengths)
        if (at // block) % 2 and place:
            bits.put(1, 1)
            if len(place) == 1:
                bits.text.append("0001" * 3)
                bits.put(next(iter(place)), 7)
                places = {next(iter(place)): ""}
            else:
                d = code_lengths(place, 15)
                lengths = [d.get(s, 0) for s in range(128)]
                for n in lengths:
                    bits.put(n, 4)
                places = codes_of(lengths)
        else:
            bits.put(0, 1)
            places = codes_of(fixed)
        for s, back in part:
            bits.text.append(codes[min(s, 285)])
            if s >= 285:
                bits.put(s - 285, 8)
            if back is not None:
                bits.text.append(places[back >> 6])
                bits.put(back & 63, 6)
    return bits.done()


# ---- PMarc

class History:
    def __init__(self) -> None:
        self.order = [*range(0x20, 0x80), *range(0, 0x20), *range(0xA0, 0xE0), *range(0x80, 0xA0), *range(0xE0, 0x100)]

    def use(self, b: int) -> int:
        at = self.order.index(b)
        self.order.insert(0, self.order.pop(at))
        return at


def in_ranges(value: int, ranges: tuple) -> tuple[int, int, int]:
    """(number of the range, value within, bits)"""
    for k, (first, bits) in enumerate(ranges):
        if first <= value < first + (1 << bits):
            return k, value - first, bits
    raise ValueError(value)


def pm1_tree(index: int) -> dict[int, str]:
    text = (Path(__file__).parents[1] / "src/formats/archives/LhaOldMethods.h").read_text("utf-8")
    row = text.split("kTrees[32][5] = {")[1].split("};")[0].replace("\n", " ").split("{")[index + 1].split("}")[0]
    tree, out = [int(x, 16) for x in row.split(",")], {}

    def walk(at: int, code: str) -> None:
        if tree[at] == 0:
            out[0] = ""
            return
        for bit, step in (("0", tree[at] >> 4), ("1", tree[at] & 15)):
            if step >= 10:
                out.setdefault(step - 10, code + bit)
            else:
                walk(at + step, code + bit)

    walk(0, "")
    return out


def pack_pm1(data: bytes, index: int) -> bytes:
    bits, m, history, tree, i, start = Bits(), Matcher(data), History(), pm1_tree(index), 0, True
    bits.put(index, 5)

    def copy_at(p: int) -> tuple | None:
        """The bits for a copy at p, and its length"""
        far = 0
        for need, start_bits, first, sizes in ((2624, "110", 2624, ((2880, 8), (3136, 9), (3648, 10), (4672, 11), (6720, 12), (1 << 60, 13))),
                                               (576, "01", 576, ((832, 8), (1088, 9), (1600, 10), (1 << 60, 11))), (64, "10", 64, ((320, 8), (1 << 60, 9))),
                                               (0, "1" + "1" * (p >= 64) + "1" * (p >= 2624), 0, ((1 << 60, 6),))):
            if p < need:
                continue
            size = next(b for upto, b in sizes if p < upto)
            n, back = m.find(p, first, min(p - 1, first + (1 << size) - 1), 244)
            if n >= 3 and n > far:
                far, found = n, (start_bits, n, back - first, size)
        if far:
            return found
        n, back = m.find(p, 0, min(p - 1, 319), 2)
        if n < 2 or (back >= 64 and p < 64):
            return None
        s = "0" + "0" * (p >= 576) + ("1" if back >= 64 else "0") * (p >= 64)
        return (s, 2, back - 64, 8) if back >= 64 else (s, 2, back, 6)

    while i < len(data):
        n, copy = 0, copy_at(i) if i else None
        while copy is None and n < 216 and i + n < len(data):
            n += 1
            copy = copy_at(i + n) if n < 216 and i + n < len(data) else None
        bits.put(1 if n else 0, 1)
        if n:
            for upto, first, head, size in ((3, 1, "", 2), (10, 4, "11", 3), (24, 11, "11111", 4), (88, 25, "111111110", 6), (216, 89, "111111111", 7)):
                if n <= upto:
                    bits.text.append(head)
                    bits.put(n - first, size)
                    break
            for b in data[i:i + n]:
                k, v, size = in_ranges(history.use(b), ((0, 4), (16, 4), (32, 5), (64, 6), (128, 6), (192, 6)))
                bits.text.append(tree[k])
                bits.put(v, size)
            i += n
        if copy:
            s, n, v, size = copy
            bits.text.append(s)
            if s[0] == "1" or s[:2] == "01" and i >= 576:
                for upto, first, head, size2 in ((5, 3, "", 2), (10, 6, "11", 3), (14, 11, "11101", 2), (22, 15, "11110", 3), (84, 23, "11111", 6),
                                                 (116, 85, "11111111110", 5), (244, 117, "11111111111", 7)):
                    if n <= upto:
                        bits.text.append(head)
                        bits.put(n - first, size2)
                        break
            bits.put(v, size)
            for b in data[i:i + n]:
                history.use(b)
            i += n
    return bits.done()


def pack_pm2(data: bytes, matches: bool = True) -> bytes:
    bits, m, history = Bits(), Matcher(data), History()
    # Codes change after 1, 2, 4, 8, 12 ... KB, at the end of the copy that gets there
    parts: list[list] = [[]]
    i, change = 0, 1024
    while i < len(data):
        if i >= change:
            parts.append([])
            change = change * 2 if change < 4096 else change + 4096
        reach = (1024, 2048, 4096)[len(parts) - 1] if len(parts) < 4 else 8192
        n, back = m.find(i, 0, min(i, reach) - 1, 256) if matches and i else (0, 0)
        near = m.find(i, 0, min(i, 64) - 1, 2) if matches and i else (0, 0)
        if n >= 3 or near[0] == 2:
            if n < 3:
                n, back = near
            if n == 2:
                parts[-1].append((8, None, back, 6))
            else:
                k, v, size = (n - 2, 0, 0) if n < 17 else in_ranges(n, ((17, 3), (25, 3), (33, 5), (65, 6), (129, 7), (256, 0)))
                k += 0 if n < 17 else 15
                if n == 256 and back:
                    n, k, v, size = 255, 19, 126, 7
                o = 0 if back < 64 else back.bit_length() - 6
                parts[-1].append((8 + k, (v, size), back - (64 << o - 1 if o else 0), None if k == 20 else 5 + o if o else 6, o))
            for b in data[i:i + n]:
                history.use(b)
            i += n
        else:
            k, v, size = in_ranges(history.use(data[i]), ((0, 3), (8, 3), (16, 4), (32, 5), (64, 5), (96, 5), (128, 6), (192, 6)))
            parts[-1].append((k, None, v, size))
            i += 1
    bits.put(0, 1)
    codes: dict[int, str] = {}
    offsets: dict[int, str] = {}
    with_offsets = False
    for at, part in enumerate(parts):
        count: dict[int, int] = {}
        place: dict[int, int] = {}
        # In the parts from 1 to 4 KB only the codes of the distances change
        for t in [t for p in parts[at:3 if at == 0 else at + 1] for t in p]:
            count[t[0]] = count.get(t[0], 0) + 1
        for t in part:
            if len(t) == 5 and t[3] is not None:
                place[t[4]] = place.get(t[4], 0) + 1
        change = at == 0 or at > 2 and not (set(count) <= set(codes) and set(place) <= set(offsets) and at % 2)
        if at > 2:
            bits.put(change, 1)
        if change:
            size = max(count) + 1
            if len(count) == 1:
                bits.put(size, 5)
                bits.put(0, 3)
                codes = {size - 1: ""}
            else:
                d = code_lengths(count, 13)
                least = min(7, min(d.values()))
                width = (max(d.values()) - least + 1).bit_length()
                bits.put(size, 5)
                bits.put(least, 3)
                bits.put(width, 3)
                for s in range(size):
                    bits.put(d[s] - least + 1 if s in d else 0, width)
                codes = codes_of([d.get(s, 0) for s in range(size)])
            with_offsets = size >= 10 and not (size == 29 and len(count) == 1)
        if with_offsets and (change or at <= 3):
            d = code_lengths(place, 7) if len(place) > 1 else {s: 1 for s in place}
            for s in range(min(5 + at, 8)):
                bits.put(d.get(s, 0), 3)
            offsets = codes_of([d.get(s, 0) for s in range(8)]) if len(place) > 1 else {s: "" for s in place}
        for t in part:
            bits.text.append(codes[t[0]])
            if len(t) == 5:
                bits.put(*t[1])
                if t[3] is None:
                    continue
                bits.text.append(offsets[t[4]])
            bits.put(t[2], t[3])
    return bits.done()


def crc16(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = crc >> 1 ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def entry(name: bytes, method: bytes, packed: bytes, data: bytes) -> bytes:
    dos = (((1989 - 1980) << 9 | 5 << 5 | 17) << 16) | (13 << 11 | 45 << 5 | 10)
    h = method + struct.pack("<IIIBB", len(packed), len(data), dos, 0x20, 0) + bytes([len(name)]) + name + struct.pack("<H", crc16(data))
    return bytes([len(h), sum(h) & 255]) + h + packed


def texts(seed: int, size: int) -> bytes:
    r = random.Random(seed)
    words = [bytes(r.randrange(97, 123) for _ in range(r.randrange(2, 9))) for _ in range(150)]
    out = bytearray()
    while len(out) < size:
        out += r.choice(words) + (b"\r\n" if r.random() < 0.1 else b" ") + (bytes(r.randrange(1, 300)) if r.random() < 0.003 else b"")
    return bytes(out[:size])


def main() -> int:
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "testdata" / "archives"
    text, more = texts(1, 9000), texts(2, 14000)
    arc = entry(b"DYNAMIC.TXT", b"-lh2-", pack_lh2(text), text) + entry(b"BLOCKS.TXT", b"-lh3-", pack_lh3(text), text)
    arc += entry(b"CPM.TXT", b"-pm1-", pack_pm1(text, 0), text) + entry(b"MSX.TXT", b"-pm2-", pack_pm2(more), more)
    (out / "lha_rare_methods.lzh").write_bytes(arc + b"\0")
    print("lha_rare_methods.lzh", len(arc) + 1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
