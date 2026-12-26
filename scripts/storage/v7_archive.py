#!/usr/bin/env python3
"""V7 lossless archives of finished build/ folders (docs/STORAGE-POLICY.md §8, build/archive/README.md).

    v7_archive.py pack    <name> <folder>...   pack build/<folder>... into build/archive/<name>.tar.zst, then
                                               extract it to build/tmp/ and compare every entry with the originals
    v7_archive.py remove  <name>               remove the originals of a packed archive, only after a second
                                               check of the archive's checksum (folders named in its manifest)
    v7_archive.py restore <name> [--dest DIR]  extract into DIR (default build/), refuse to overwrite, verify
    v7_archive.py verify  <name>               extract to build/tmp/ and compare with the manifest (changes nothing)
    v7_archive.py list                         the archives (build/archive/INDEX.tsv)

Folders are given relative to build/. The archive is a plain POSIX tar (nanosecond times, modes, symbolic links and
hard links kept) compressed with zstd --long=30: restore needs only `zstd -dc --long=30 X.tar.zst | tar -x`.
Files are stored largest first and identical contents next to each other, so copies cost almost nothing.
The manifest (<name>.manifest.json) lists every entry with type, mode, mtime_ns, size, SHA-256 and link target;
a check passes only when the extracted tree matches it entry for entry and nothing else is present.
"""
import argparse, datetime, hashlib, json, os, shutil, stat, subprocess, sys, tempfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(REPO, 'build')
ARCHIVE = os.path.join(BUILD, 'archive')
TMP = os.path.join(BUILD, 'tmp')
LONG = '--long=30'


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''):
            h.update(b)
    return h.hexdigest()


def scan(base, folders):
    """Entries of build/<folder>... (relative to base), without following symbolic links."""
    entries = []
    for top in folders:
        top_abs = os.path.join(base, top)
        if not os.path.isdir(top_abs) or os.path.islink(top_abs):
            sys.exit(f'not a folder: {top_abs}')
        for root, dirs, files in os.walk(top_abs):
            dirs.sort()
            rel_root = os.path.relpath(root, base)
            st = os.lstat(root)
            entries.append({'t': 'd', 'p': rel_root, 'm': stat.S_IMODE(st.st_mode), 'mt': st.st_mtime_ns})
            for name in sorted(files + [d for d in dirs if os.path.islink(os.path.join(root, d))]):
                p = os.path.join(root, name)
                st = os.lstat(p)
                rel = os.path.join(rel_root, name)
                if stat.S_ISLNK(st.st_mode):
                    entries.append({'t': 'l', 'p': rel, 'target': os.readlink(p), 'mt': st.st_mtime_ns})
                elif stat.S_ISREG(st.st_mode):
                    entries.append({'t': 'f', 'p': rel, 'm': stat.S_IMODE(st.st_mode), 'mt': st.st_mtime_ns,
                                    's': st.st_size, 'h': sha256(p), 'ino': f'{st.st_dev}:{st.st_ino}',
                                    'nl': st.st_nlink})
                else:
                    sys.exit(f'unsupported entry (device, socket or fifo): {p}')
            dirs[:] = [d for d in dirs if not os.path.islink(os.path.join(root, d))]
    return entries


def hardlink_groups(entries):
    groups = {}
    for e in entries:
        if e['t'] == 'f' and e['nl'] > 1:
            groups.setdefault(e['ino'], []).append(e['p'])
    return [sorted(v) for v in groups.values() if len(v) > 1]


def compare(entries, base, folders):
    """Problems between the manifest and the tree under base (empty = identical)."""
    problems = []
    seen = scan(base, folders) if all(os.path.isdir(os.path.join(base, f)) for f in folders) else None
    if seen is None:
        return ['a top folder is missing after extraction']
    want = {e['p']: e for e in entries}
    have = {e['p']: e for e in seen}
    for p in sorted(set(want) - set(have)):
        problems.append(f'missing: {p}')
    for p in sorted(set(have) - set(want)):
        problems.append(f'extra: {p}')
    for p in sorted(set(want) & set(have)):
        a, b = want[p], have[p]
        keys = ('t', 'target') if a['t'] == 'l' else ('t', 'm', 'mt') if a['t'] == 'd' else ('t', 'm', 'mt', 's', 'h')
        for k in keys:
            if a.get(k) != b.get(k):
                problems.append(f'{k} differs: {p}')
    # hard links: names that shared one file must share one file again
    inode_of = {e['p']: e.get('ino') for e in seen}
    for g in hardlink_groups(entries):
        present = [p for p in g if p in inode_of]
        if len({inode_of[p] for p in present}) > 1:
            problems.append(f'hard link group split: {g[0]} (+{len(g) - 1})')
    return problems


def index_rows():
    path = os.path.join(ARCHIVE, 'INDEX.tsv')
    if not os.path.exists(path):
        return []
    with open(path) as f:
        return [line.rstrip('\n').split('\t') for line in f if line.strip() and not line.startswith('name\t')]


def write_index(rows):
    path = os.path.join(ARCHIVE, 'INDEX.tsv')
    with open(path + '.new', 'w') as f:
        f.write('name\tarchive_sha256\tarchive_bytes\toriginal_bytes\tentries\tpacked\toriginals\tfolders\n')
        for r in rows:
            f.write('\t'.join(r) + '\n')
    os.replace(path + '.new', path)


def manifest_path(name):
    return os.path.join(ARCHIVE, name + '.manifest.json')


def archive_path(name):
    return os.path.join(ARCHIVE, name + '.tar.zst')


def extract(arc, dest):
    z = subprocess.Popen(['zstd', '-dc', LONG, '-q', arc], stdout=subprocess.PIPE)
    t = subprocess.run(['tar', '-x', '--format=posix', '-p', '--delay-directory-restore', '-f', '-', '-C', dest],
                       stdin=z.stdout)
    z.stdout.close()
    if z.wait() != 0 or t.returncode != 0:
        sys.exit(f'extraction of {arc} failed')


def make_writable_and_remove(path):
    def onerror(func, p, _exc):
        parent = os.path.dirname(p)
        os.chmod(parent, os.lstat(parent).st_mode | stat.S_IWUSR | stat.S_IXUSR)
        if os.path.isdir(p) and not os.path.islink(p):
            os.chmod(p, os.lstat(p).st_mode | stat.S_IWUSR | stat.S_IXUSR | stat.S_IRUSR)
        func(p)
    for root, dirs, _files in os.walk(path):
        for d in dirs:
            dp = os.path.join(root, d)
            if not os.path.islink(dp):
                os.chmod(dp, os.lstat(dp).st_mode | stat.S_IWUSR | stat.S_IXUSR | stat.S_IRUSR)
    os.chmod(path, os.lstat(path).st_mode | stat.S_IWUSR | stat.S_IXUSR | stat.S_IRUSR)
    shutil.rmtree(path, onerror=onerror)


def verify_into_tmp(name, entries, folders):
    os.makedirs(TMP, exist_ok=True)
    stage = tempfile.mkdtemp(prefix=f'verify-{name}-', dir=TMP)
    try:
        extract(archive_path(name), stage)
        return compare(entries, stage, folders)
    finally:
        make_writable_and_remove(stage)


def cmd_pack(a):
    name, folders = a.name, [f.strip('/') for f in a.folders]
    for f in folders:
        if '/' in f and not a.allow_subfolders:
            sys.exit(f'{f}: give top folders of build/ (or --allow-subfolders)')
    if os.path.exists(archive_path(name)) or os.path.exists(manifest_path(name)):
        sys.exit(f'{name} exists already')
    os.makedirs(ARCHIVE, exist_ok=True)
    entries = scan(BUILD, folders)
    files = [e for e in entries if e['t'] == 'f']
    total = sum(e['s'] for e in files)
    print(f'{name}: {len(entries)} entries, {total / 2**30:.2f} GiB in {len(folders)} folders', flush=True)
    # order: folders, links, then files largest first with identical contents together
    order = [e['p'] for e in entries if e['t'] == 'd'] + [e['p'] for e in entries if e['t'] == 'l'] + \
            [e['p'] for e in sorted(files, key=lambda e: (-e['s'], e['h'], e['p']))]
    listing = os.path.join(ARCHIVE, f'.{name}.list')
    with open(listing, 'wb') as f:
        for p in order:
            f.write(p.encode('utf-8', 'surrogateescape') + b'\0')
    part = archive_path(name) + '.part'
    with open(part, 'wb') as out:
        t = subprocess.Popen(['tar', '-c', '--format=posix', '-f', '-', '-C', BUILD, '--no-recursion',
                              '--null', '-T', listing], stdout=subprocess.PIPE)
        z = subprocess.run(['zstd', '-q', f'-{a.level}', LONG, f'-T{a.threads}', '-c'], stdin=t.stdout, stdout=out)
        t.stdout.close()
        if t.wait() != 0 or z.returncode != 0:
            os.remove(part)
            os.remove(listing)
            sys.exit('packing failed')
    os.remove(listing)
    os.replace(part, archive_path(name))
    arc_sha = sha256(archive_path(name))
    manifest = {'name': name, 'folders': folders, 'packed': datetime.datetime.now().isoformat(timespec='seconds'),
                'archive_sha256': arc_sha, 'original_bytes': total, 'entries': entries,
                'restore': f'zstd -dc {LONG} {name}.tar.zst | tar -x --format=posix -p -C <build folder>'}
    with open(manifest_path(name), 'w') as f:
        json.dump(manifest, f)
    print(f'packed: {os.path.getsize(archive_path(name)) / 2**30:.2f} GiB, checking ...', flush=True)
    problems = verify_into_tmp(name, entries, folders)
    if problems:
        print('\n'.join(problems[:50]))
        sys.exit(f'{name}: CHECK FAILED ({len(problems)} problems); originals untouched')
    os.chmod(archive_path(name), 0o444)
    os.chmod(manifest_path(name), 0o444)
    rows = [r for r in index_rows() if r[0] != name]
    rows.append([name, arc_sha, str(os.path.getsize(archive_path(name))), str(total), str(len(entries)),
                 manifest['packed'], 'present', ' '.join(folders)])
    write_index(rows)
    print(f'{name}: CHECK OK, every entry identical; originals still present (v7_archive.py remove {name})')


def load(name):
    with open(manifest_path(name)) as f:
        m = json.load(f)
    if sha256(archive_path(name)) != m['archive_sha256']:
        sys.exit(f'{name}: archive checksum differs from its manifest')
    return m


def cmd_remove(a):
    m = load(a.name)
    for f in m['folders']:
        p = os.path.join(BUILD, f)
        if os.path.isdir(p):
            print(f'removing {p}', flush=True)
            make_writable_and_remove(p)
    rows = index_rows()
    for r in rows:
        if r[0] == a.name:
            r[6] = 'removed ' + datetime.date.today().isoformat()
    write_index(rows)


def cmd_restore(a):
    m = load(a.name)
    dest = os.path.abspath(a.dest or BUILD)
    for f in m['folders']:
        if os.path.exists(os.path.join(dest, f)):
            sys.exit(f'{os.path.join(dest, f)} exists: restore elsewhere with --dest')
    os.makedirs(dest, exist_ok=True)
    extract(archive_path(a.name), dest)
    problems = compare(m['entries'], dest, m['folders'])
    print('\n'.join(problems[:50]) if problems else f'restored to {dest}, every entry identical')
    if problems:
        sys.exit(1)


def cmd_verify(a):
    m = load(a.name)
    problems = verify_into_tmp(a.name, m['entries'], m['folders'])
    print('\n'.join(problems[:50]) if problems else f'{a.name}: OK ({len(m["entries"])} entries)')
    sys.exit(1 if problems else 0)


def cmd_list(_a):
    for r in index_rows():
        print(f'{r[0]:40s} {int(r[2]) / 2**30:7.2f} GiB (was {int(r[3]) / 2**30:7.2f})  originals {r[6]}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p = sub.add_parser('pack'); p.add_argument('name'); p.add_argument('folders', nargs='+')
    p.add_argument('--level', type=int, default=9); p.add_argument('--threads', type=int, default=4)
    p.add_argument('--allow-subfolders', action='store_true')
    p.set_defaults(fn=cmd_pack)
    for n, fn in (('remove', cmd_remove), ('verify', cmd_verify)):
        p = sub.add_parser(n); p.add_argument('name'); p.set_defaults(fn=fn)
    p = sub.add_parser('restore'); p.add_argument('name'); p.add_argument('--dest'); p.set_defaults(fn=cmd_restore)
    p = sub.add_parser('list'); p.set_defaults(fn=cmd_list)
    a = ap.parse_args()
    a.fn(a)


if __name__ == '__main__':
    main()
