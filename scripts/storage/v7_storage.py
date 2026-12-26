#!/usr/bin/env python3
"""V7 storage audit and cleanup (docs/STORAGE-POLICY.md).

    v7_storage.py audit  [--report out.json]          what would be removed, and why (changes nothing)
    v7_storage.py clean  [--report out.json] --apply  removes it (without --apply: the same as audit)

Only these kinds of files are ever removed, and only inside build/:

  scratch    whole scratch folders, recognised strictly (build/tmp/, PkgTool dotnet.XXXX, host-test tmp/ and ttmp/
             holding atomic/ + cachetest/, build/verify-extract-*, build/guard-test-*), never in preserved places

  compiled   ELF executables / shared objects, object files (.o), static libraries (.a) and precompiled
             headers (.pch, .gch) in folders that are not preserved: the build scripts make them again from the
             sources and the toolchain
  duplicate  a file whose content (SHA-256, compared byte for byte after the hash) equals a file that stays: the
             copy in a preserved place, otherwise the one with the shortest path; files under 1 MiB are not
             considered

Only with --frame-dumps (the owner's choice, never the default):

  frame-dump raw frame dumps (.y, .yuv, .y4m) of finished picture investigations in work folders that are not
             preserved, made on the PC (never in a folder named for console evidence, captures, FTP, physical or
             hardware results or an investigation, nor in a source snapshot); the measurements made from them (.csv, .log) stay. They cannot be made again without the
             experiment builds of their time, so they are not removed automatically.

Never removed: anything outside build/; anything git tracks; symbolic links (and nothing is followed through
them); the preserved places below; every build/<folder>/<name> path a tracked script or test names; text, logs, scripts and sources anywhere (they are the evidence and they are
small); every other file (unclassified files stay and are listed in the report).
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(REPO, 'build')

# preserved places under build/ (path prefixes relative to build/, and folder-name patterns)
PRESERVED_PREFIXES = [
    'checkpoint-',                 # sealed checkpoints (every one of them)
    'v7-release-final/',           # release assets, release source bundles, superseded asset sets
    'v7-release-1.0.0/',           # the 1.0.0 final build: engineering checkpoint, Lite / Premium, source bundle, kits
    'v7-4k-candidate/',            # the 4K candidate NG28FIX1K (docs/ng28fix1r-4k): its FFmpeg prefix and checkpoint
    'v7-4k-final/',                # the final 4K candidate NG28FIX1K2 (docs/ng28fix1k2): its checkpoint and USB writer
    'v7-release-final-1.0.0/',     # 1.0.0 as released: NG28FIX1K3, Lite / Premium R100-a36092f657bd, source bundle, kits
    'console-reports/',            # reports fetched from the console: unique evidence
    'xtream-samples/',             # private samples (scripts/fetch-xtream-samples.py): user data
    'v7-hwdec-player-1-media/',    # validation media and its manifest: an input of the checkpoint builds
    'ng3-host/',                   # the host mpv / FFmpeg the quality checks run (tests/v7-ng8, ng9, ng15)
    'hwtest/',                     # the console test kit and its media (scripts/hwtest)
    # 2026-12-13 (docs/storage-2026-12-13): launch material, private plans and inputs that no rule may touch
    'marketing-motion/',           # launch videos, lossless masters, CC films, the published restore demo frames
    'holiday-2026/',               # the campaign restore workflow (RESTORE.md, due 2027-01-01)
    'launch-materials-1.0.0/',     # 1.0.0 launch texts and graphics
    'premium-separation/',         # the Premium 2.0 plan (private)
    'v7-launch-work/diagnostics-input',   # the owner's console diagnostics (both copies)
    'checkpoints-archive/',        # the SquashFS archive of the sealed checkpoints and its manifests
    'ui-preview/art/',             # inputs of tests/ui-preview
    'ui-preview/hls/',
    'v7-4k-work/fate-suite/',      # FFmpeg conformance samples (file names matter)
    'v7-ng26-work/footage/',       # test footage read by tests
    'v7-ng7-work/validation-media-ng7/',
    'v7-ng22-work/console/',       # console captures and reports of NG22 (kept whole, even where a copy exists)
    'v7-ng18fix3-work/evidence-ftp/',
    'hwdec-investigation-',        # hardware investigations and their inputs
    'release-v0.',                 # the published v0.x release packages
    'hwdec-suite-1-assets/',       # hardware-decoder test media
    'host-ass/',                   # host libass / TLS reference builds read by the subtitle and HTTPS tests
    'host-tls/',
    'v7-ng20-host/mpv-net/',       # host mpv/FFmpeg reference build of the network and colour checks
    'fuzz/corpus-',                # fuzz corpora: grown by every run, cannot be made again
    # 2026-12-14 (owner brief, Smart Sync engineering phase): the sync research and its evidence, kept whole: frozen
    # aligner binaries whose sha256 the reports cite (bin/*-r1, frozen-*.sha256), the Silero weights, the open-media
    # corpus and its derived dubs, truth files, results. The duplicate rule would otherwise take the media copies
    # shared between the three studies (3.67 GB, audit 2026-12-14). 2026-12-23: the subtitle sync's own files were
    # deleted on the owner's order; what is here serves the dub matching
    'v7-research-sync-work/',      # R0 (docs/research-sync-2026-12/REPORT.md)
    'v7-r1-sync-work/',            # R1 (REPORT-R1.md)
    'v7-r2-sync-work/',            # R2 (REPORT-R2.md, CORPUS-R2.md): dev / holdout protocol and frozen hashes
    'v7-sync-eng/',                # the engineering phase after R2: validation corpus, results, engineering packages
    # 2026-12-15 (owner brief, next major development cycle): its work folder whole (validation media, tools,
    # evidence, engineering packages; the media are copies of build/checkpoint-v7-sync1val's, made by its tool)
    'v7-next-work/',
    # 2026-12-16 (NEXT1-FIX1): the package the owner's console retest runs (its ELF and linker map read the reports'
    # addresses), its checkpoint, its deliverable, the extracted console reports and the validation logs. The
    # superseded / failed FIX1 builds beside it keep their PKG (packages/) and logs only
    'v7-next1fix1-work/package-NEXT1FIX1/',
    'v7-next1fix1-work/checkpoints/',
    'v7-next1fix1-work/deliverable-',
    'v7-next1fix1-work/next1-full/',
    'v7-next1fix1-work/sync1val-full',
    'v7-next1fix1-work/validation/',
    'v7-next1fix1-work/cleanup/',
    # 2026-12-19 (NATIVE5-FIX4 console analysis): NEXT4 is the owner's fallback build and has no build/checkpoint-*
    # folder: its package folder (PKG, the ELF and linker map that read the console reports' addresses) and its
    # checkpoint stay whole
    'v7-next4-work/package-NEXT4b/',
    'v7-next4-work/checkpoints/',
    # 2026-12-20 (project cleanup): the published 1.1.0 / 1.1.1 releases and the private 1.0.1 packages have no
    # build/checkpoint-* folder: their package folders (PKGs, ELFs and linker maps for crash addresses, SHA256SUMS),
    # kits, source archives and the 1.1.1 publish worktree stay whole and byte-identical
    'v7-rel110-work/rc4/',
    'v7-rel110-work/kits-rc4/',
    'v7-rel110-work/source-rc4/',
    'v7-hotfix-1.1.1/',
    'v7-rel120-work/rc5/',         # 1.2.0 as built: Lite / Premium R120-fd3fcedcf48d (rc3 and rc4 superseded, never published)
    'v7-release-1.2.0/',           # the kits made from them: GitHub, PKG-Zone, Patreon
    'v7-hotfix-1.0.1/pkg-20261220b/',
    # 2026-12-20 (second cleanup): the lossless archives of finished folders (scripts/storage/v7_archive.py, their
    # manifests and INDEX.tsv) and the cleanup records
    'archive/',
    'cleanup-',
]
# scratch (2026-12-20): removed whole by `clean`, text included, because nothing in it is a record. Recognised strictly:
#   build/tmp/...                     the scratch area for builds and tests (see build/README.md)
#   <any>/dotnet.XXXX/                a PkgTool runtime extraction folder (only PkgTool.Core inside)
#   <any>/tmp/ or <any>/ttmp/         a host-test PS4IPTV_TEST_TMP folder (it holds atomic/ and cachetest/)
#   build/verify-extract-*, build/guard-test-*   verification scratch (may hold extracted PKG data)
# A preserved place, a read-only folder and anything git tracks are never scratch.
SCRATCH = []
# paths under build/ that a tracked script or test names (build/<folder>/<name>): kept whole, found at run time
# (test inputs, ground truth, reference builds and outputs that later tests compare against)
REFERENCED = []
PRESERVED_PARTS = {'tools', 'evidence', 'docs', 'provenance'}   # a folder of this name anywhere: kept whole
# 2026-12-19 (NATIVE5-FIX4 console analysis): a folder whose name starts with one of these, anywhere, is kept whole:
# the console reports a phase backed up from the USB stick and what was made from them (build/v7-n5f3-work/console-n5f3,
# console-next4, ...). Their captures are often byte-identical across builds, and the duplicate rule would otherwise
# leave one phase's evidence only inside another phase's folder
PRESERVED_PART_PREFIXES = ('console-',)
# install prefixes anywhere under build/ (a folder with lib/ and include/, e.g. build/v7-ng26fix1-work/ffmpeg-hw/prefix,
# the FFmpeg the checkpoint and release builds link: tests/v7-ng3-recovery/build_inputs.py): kept whole, found at run
PREFIXES = []

TEXT_EXT = {'.txt', '.md', '.log', '.json', '.csv', '.tsv', '.xml', '.html', '.py', '.sh', '.ps1', '.cpp', '.cc',
            '.c', '.h', '.hpp', '.patch', '.diff', '.cmake', '.yml', '.yaml', '.ini', '.cfg', '.conf', '.srt', '.ass',
            '.vtt', '.m3u', '.m3u8', '.sha256', '.sig'}
COMPILED_EXT = {'.o', '.obj', '.a', '.pch', '.gch'}
FRAME_EXT = {'.y', '.yuv', '.y4m'}
MIN_DUP = 1 << 20


def rel(path):
    return os.path.relpath(path, BUILD)


def find_prefixes():
    out = []
    for root, dirs, names in os.walk(BUILD, followlinks=False):
        if 'lib' in dirs and 'include' in dirs:
            out.append(rel(root).replace(os.sep, '/') + '/')
            dirs[:] = []          # everything below is part of it
    return out


def find_referenced():
    """build/<folder>/<name> paths named in tracked scripts, tests and CMake files (existing ones only)."""
    try:
        names = subprocess.run(['git', '-C', REPO, 'ls-files', '-z', 'scripts', 'tests', 'cmake', 'CMakeLists.txt'],
                               capture_output=True, check=True).stdout.decode('utf-8', 'replace').split('\0')
    except (OSError, subprocess.CalledProcessError):
        sys.exit('git ls-files failed: refusing to plan without knowing what scripts and tests use')
    out = set()
    for n in names:
        if not n:
            continue
        try:
            with open(os.path.join(REPO, n), errors='replace') as f:
                text = f.read()
        except OSError:
            continue
        for m in re.finditer(r'build/([A-Za-z0-9._-]+)/([A-Za-z0-9._-]+)', text):
            p = m.group(1) + '/' + m.group(2).rstrip('.')
            if os.path.lexists(os.path.join(BUILD, p)):
                out.add(p)
    return sorted(out)


def find_scratch():
    out = []
    tmp = os.path.join(BUILD, 'tmp')
    if os.path.isdir(tmp) and not os.path.islink(tmp):
        out.append('tmp')
    for root, dirs, _names in os.walk(BUILD, followlinks=False):
        dirs[:] = [d for d in dirs if not os.path.islink(os.path.join(root, d))]
        r = rel(root).replace(os.sep, '/')
        if r == 'archive' or r.startswith('archive/') or root == tmp:
            dirs[:] = []
            continue
        keep = []
        for d in dirs:
            full = os.path.join(root, d)
            rd = (r + '/' + d) if r != '.' else d
            try:
                inside = set(os.listdir(full))
            except OSError:
                continue
            hit = (re.fullmatch(r'dotnet\.[A-Za-z0-9]{4,}', d) and inside == {'PkgTool.Core'}) or \
                  (d in ('tmp', 'ttmp') and {'atomic', 'cachetest'} <= inside) or \
                  (r == '.' and (d.startswith('verify-extract-') or d.startswith('guard-test-')))
            if hit and not preserved(rd + '/x') and os.access(full, os.W_OK):
                out.append(rd)
            else:
                keep.append(d)
        dirs[:] = keep
    return out


def preserved(relpath):
    r = relpath.replace(os.sep, '/')
    if any(r.startswith(p) or r + '/' == p for p in PRESERVED_PREFIXES):
        return True
    if any(r.startswith(p) for p in PREFIXES):
        return True
    if any(r == p or r.startswith(p + '/') for p in REFERENCED):
        return True
    parts = r.split('/')[:-1]
    return any(p in PRESERVED_PARTS or p.startswith(PRESERVED_PART_PREFIXES) for p in parts)


def is_elf(path):
    try:
        with open(path, 'rb') as f:
            return f.read(4) == b'\x7fELF'
    except OSError:
        return False


def git_tracked():
    try:
        out = subprocess.run(['git', '-C', REPO, 'ls-files', '-z', 'build'], capture_output=True, check=True).stdout
        return {os.path.join(REPO, p) for p in out.decode('utf-8', 'replace').split('\0') if p}
    except (OSError, subprocess.CalledProcessError):
        return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while True:
            b = f.read(4 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def same_bytes(a, b):
    with open(a, 'rb') as fa, open(b, 'rb') as fb:
        while True:
            x = fa.read(4 << 20)
            y = fb.read(4 << 20)
            if x != y:
                return False
            if not x:
                return True


def inventory():
    files = []   # (path, size, inode key)
    for root, dirs, names in os.walk(BUILD, followlinks=False):
        dirs[:] = [d for d in dirs if not os.path.islink(os.path.join(root, d))]
        for n in names:
            p = os.path.join(root, n)
            try:
                st = os.lstat(p)
            except OSError:
                continue
            if not os.path.isfile(p) or os.path.islink(p):
                continue
            files.append((p, st.st_size, (st.st_dev, st.st_ino), st.st_nlink))
    return files


def du(path):
    total = 0
    seen = set()
    for root, dirs, names in os.walk(path, followlinks=False):
        for n in names:
            p = os.path.join(root, n)
            try:
                st = os.lstat(p)
            except OSError:
                continue
            key = (st.st_dev, st.st_ino)
            if key in seen:
                continue
            seen.add(key)
            total += st.st_blocks * 512
    return total


def plan(frame_dumps=False):
    tracked = git_tracked()
    if tracked is None:
        sys.exit('git ls-files failed: refusing to plan without knowing what git tracks')
    PREFIXES[:] = find_prefixes()
    REFERENCED[:] = find_referenced()
    SCRATCH[:] = find_scratch()
    files = inventory()
    remove = {}    # path -> (reason, size, detail)
    keep_reason = {}
    for p, size, key, nlink in files:
        r = rel(p)
        ext = os.path.splitext(p)[1].lower()
        if p in tracked:
            keep_reason[p] = 'tracked by git'
        elif not os.access(os.path.dirname(p), os.W_OK):
            keep_reason[p] = 'protected (read-only folder)'   # someone made it read-only on purpose
        elif preserved(r):
            keep_reason[p] = 'preserved place'
        elif any(r.replace(os.sep, '/').startswith(d + '/') for d in SCRATCH):
            remove[p] = ('scratch', size, 'test / build scratch folder')
        elif '/v7-player/' in '/' + r.replace(os.sep, '/'):
            keep_reason[p] = 'source tree (an unpacked source bundle or snapshot)'   # its test assets are source
        elif ext in TEXT_EXT:
            keep_reason[p] = 'text / evidence'
        elif ext in COMPILED_EXT or (size >= 4096 and is_elf(p)):
            remove[p] = ('compiled', size, 'ELF' if ext not in COMPILED_EXT else ext)
        elif ext in FRAME_EXT and frame_dumps and any(w in part for part in r.replace(os.sep, '/').split('/')[:-1]
                                                      for w in ('evidence', 'console', 'capture', 'ftp', 'physical',
                                                                'hardware', 'investigation')) \
                or ext in FRAME_EXT and frame_dumps and 'cap' in r.replace(os.sep, '/').split('/')[:-1]:
            keep_reason[p] = 'console capture or evidence (frames from a console run cannot be made again)'
        elif ext in FRAME_EXT and frame_dumps and '/snap/' in '/' + r.replace(os.sep, '/'):
            keep_reason[p] = 'source snapshot'
        elif ext in FRAME_EXT and frame_dumps:
            remove[p] = ('frame-dump', size, ext)
        elif ext in FRAME_EXT:
            keep_reason[p] = 'frame dump (kept: --frame-dumps removes)'

        else:
            keep_reason[p] = 'unclassified'
    # duplicates: among the files that would stay, same size -> same hash -> same bytes
    by_size = {}
    for p, size, key, nlink in files:
        if p in remove or size < MIN_DUP or p in tracked:
            continue
        by_size.setdefault(size, []).append((p, key))
    hashed = 0
    for size, group in by_size.items():
        if len(group) < 2:
            continue
        by_hash = {}
        for p, key in group:
            try:
                h = sha256(p)
            except OSError:
                continue
            hashed += size
            by_hash.setdefault(h, []).append((p, key))
        for h, same in by_hash.items():
            if len(same) < 2:
                continue
            # the copy that stays: a preserved one, else the shortest path (then alphabetical)
            same.sort(key=lambda x: (0 if preserved(rel(x[0])) else 1, len(x[0]), x[0]))
            keeper, keeper_key = same[0]
            for p, key in same[1:]:
                if preserved(rel(p)) or keep_reason.get(p) in ('text / evidence', 'protected (read-only folder)'):
                    continue
                if key == keeper_key:
                    continue            # a hard link to the keeper: removing it frees nothing
                if not same_bytes(p, keeper):
                    continue
                remove[p] = ('duplicate', size, rel(keeper) + ' sha256 ' + h[:16])
                keep_reason.pop(p, None)
    return files, remove, keep_reason, hashed


def top_folder(r):
    parts = r.replace(os.sep, '/').split('/')
    return parts[0] if len(parts) > 1 else '(files in build/)'


def report(files, remove, keep_reason, hashed, applied, before_bytes, after_bytes, out):
    by_reason = {}
    by_folder = {}
    for p, (reason, size, detail) in remove.items():
        by_reason[reason] = by_reason.get(reason, 0) + size
        f = top_folder(rel(p))
        by_folder[f] = by_folder.get(f, 0) + size
    kept = {}
    for p, size, key, nlink in files:
        if p in remove:
            continue
        reason = keep_reason.get(p, 'unclassified')
        f = top_folder(rel(p))
        kept.setdefault(f, {}).setdefault(reason, 0)
        kept[f][reason] += size
    data = {
        'time': time.strftime('%Y-%m-%d %H:%M:%S'),
        'applied': applied,
        'build_bytes_before': before_bytes,
        'build_bytes_after': after_bytes,
        'remove_bytes': sum(v[1] for v in remove.values()),
        'remove_files': len(remove),
        'remove_by_reason': by_reason,
        'remove_by_folder': dict(sorted(by_folder.items(), key=lambda x: -x[1])),
        'kept_by_folder': dict(sorted(kept.items(), key=lambda x: -sum(x[1].values()))),
        'hashed_bytes': hashed,
        'install_prefixes_kept': PREFIXES,
        'referenced_paths_kept': REFERENCED,
        'removed': sorted([[rel(p), r, s, d] for p, (r, s, d) in remove.items()], key=lambda x: -x[2]),
    }
    if out:
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        with open(out, 'w') as f:
            json.dump(data, f, indent=1)
    gb = lambda b: '%.2f GB' % (b / 1e9)
    print('build/ before: %s' % gb(before_bytes))
    print('%s: %d files, %s' % ('removed' if applied else 'would remove', len(remove), gb(data['remove_bytes'])))
    for reason, b in sorted(by_reason.items(), key=lambda x: -x[1]):
        print('  %-10s %s' % (reason, gb(b)))
    print('largest folders freed:')
    for f, b in list(data['remove_by_folder'].items())[:15]:
        print('  %10s  %s' % (gb(b), f))
    if applied:
        print('build/ after: %s (freed %s)' % (gb(after_bytes), gb(before_bytes - after_bytes)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('command', choices=['audit', 'clean'])
    ap.add_argument('--apply', action='store_true', help='clean: really remove')
    ap.add_argument('--report', help='write the full list (JSON) here')
    ap.add_argument('--frame-dumps', action='store_true', help='also raw frame dumps (see above; owner decision)')
    ap.add_argument('--keep', action='append', default=[], metavar='PREFIX',
                    help='also keep this path prefix under build/ whole, relative to build/ (e.g. v7-ng28-work)')
    a = ap.parse_args()
    for k in a.keep:
        PRESERVED_PREFIXES.append(k.strip("/") + "/")
    if not os.path.isdir(BUILD):
        sys.exit('no build/ folder')
    before = du(BUILD)
    files, remove, keep_reason, hashed = plan(a.frame_dumps)
    applied = a.command == 'clean' and a.apply
    failed = 0
    not_removed = set()
    if applied:
        tracked = git_tracked() or set()
        for p in sorted(remove):
            real = os.path.realpath(p)
            if not real.startswith(BUILD + os.sep) or os.path.islink(p) or p in tracked:
                print('refused: ' + p, file=sys.stderr)
                failed += 1
                not_removed.add(p)
                continue
            try:
                os.remove(p)
            except OSError as e:
                print('could not remove %s: %s' % (p, e), file=sys.stderr)
                failed += 1
                not_removed.add(p)
        # folders left empty by the removal (only those that held removed files)
        dirs = sorted({os.path.dirname(p) for p in remove}, key=len, reverse=True)
        for d in dirs:
            while d.startswith(BUILD + os.sep) and d != BUILD:
                try:
                    os.rmdir(d)
                except OSError:
                    break
                d = os.path.dirname(d)
        # scratch folders: their empty subfolders too (build/tmp itself stays)
        for sd in SCRATCH:
            top = os.path.join(BUILD, sd)
            for root, dirs, names in os.walk(top, topdown=False):
                for d in dirs:
                    dp = os.path.join(root, d)
                    if not os.path.islink(dp):
                        try:
                            os.rmdir(dp)
                        except OSError:
                            pass
            if sd != 'tmp':
                try:
                    os.rmdir(top)
                except OSError:
                    pass
    for p in not_removed:
        keep_reason[p] = 'could not be removed'
        remove.pop(p, None)
    after = du(BUILD) if applied else before
    report(files, remove, keep_reason, hashed, applied, before, after, a.report)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
