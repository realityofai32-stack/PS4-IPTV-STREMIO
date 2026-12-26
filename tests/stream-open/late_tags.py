#!/usr/bin/env python3
"""A Matroska file as mkvmerge writes most releases: its Tags stand after the last cluster, next to the Cues, so a
player that reads every header goes to the file's end and back before it plays. FFmpeg's muxer puts them in front: the
front copy becomes a Void, the same element is appended and the SeekHead points at it.
Usage: late_tags.py <in.mkv> <out.mkv>"""
import shutil
import sys

TAGS, SEEKHEAD, SEGMENT, CLUSTER, VOID, SEEK = 0x1254C367, 0x114D9B74, 0x18538067, 0x1F43B675, 0xEC, 0x4DBB


def number(b, at, keep):
    first, n, mask = b[at], 1, 0x80
    while not first & mask:
        n, mask = n + 1, mask >> 1
    v = first if keep else first & (mask - 1)
    for x in b[at + 1:at + n]:
        v = v << 8 | x
    return v, n


def main(src, dst):
    shutil.copyfile(src, dst)
    with open(dst, "r+b") as f:
        head = bytearray(f.read(1 << 20))
        at = 0
        _, n = number(head, 0, True)
        size, m = number(head, n, False)
        at = n + m + size                       # past the EBML header
        ident, n = number(head, at, True)
        assert ident == SEGMENT
        size_at = at + n
        size, m = number(head, size_at, False)
        start = size_at + m
        found = {}
        at = start
        while True:
            ident, n = number(head, at, True)
            length, k = number(head, at + n, False)
            if ident == CLUSTER:
                break
            found.setdefault(ident, (at, n + k, length))
            at += n + k + length
        t_at, t_head, t_len = found[TAGS]
        whole = t_head + t_len
        element = bytes(head[t_at:t_at + whole])
        head[t_at:t_at + 9] = bytes([0xEC, 0x01]) + (whole - 9).to_bytes(7, "big")
        f.seek(0, 2)
        end = f.tell()
        assert start + size == end, "the segment has a size"
        f.write(element)
        # the SeekHead anew (its short numbers have no room for the end of the file), over the old one and its Void
        s_at, s_head, s_len = found[SEEKHEAD]
        v_at, v_head, v_len = found[VOID]
        assert v_at == s_at + s_head + s_len, "FFmpeg leaves room behind the SeekHead"
        room = v_at + v_head + v_len - s_at
        entries, p, stop = b"", s_at + s_head, s_at + s_head + s_len
        while p < stop:
            ident, n = number(head, p, True)
            length, k = number(head, p + n, False)
            if ident == SEEK:
                body = bytes(head[p + n + k:p + n + k + length])
                name = body[3:3 + (body[2] & 0x7F)]
                rest = body[3 + len(name):]
                where = int.from_bytes(rest[3:3 + (rest[2] & 0x7F)], "big")
                if int.from_bytes(name, "big") == TAGS:
                    where = end - start
                one = b"\x53\xAB" + bytes([0x80 | len(name)]) + name + b"\x53\xAC\x88" + where.to_bytes(8, "big")
                entries += b"\x4D\xBB" + bytes([0x80 | len(one)]) + one
            p += n + k + length
        new = SEEKHEAD.to_bytes(4, "big") + bytes([0x80 | len(entries)]) + entries
        left = room - len(new)
        assert left >= 9 and len(entries) < 127
        head[s_at:s_at + room] = new + bytes([0xEC, 0x01]) + (left - 9).to_bytes(7, "big") + bytes(left - 9)
        head[size_at:size_at + m] = ((1 << (7 * m)) | (size + whole)).to_bytes(m, "big")
        f.seek(0)
        f.write(head)


main(sys.argv[1], sys.argv[2])
