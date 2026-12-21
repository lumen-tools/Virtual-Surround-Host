#!/usr/bin/env python3
# Virtual Surround Host - builds the AutoEq profiles that come with the program (offline use).
#
# Reads AutoEq's "Recommended Results" (results/README.md: one measurement per headphone) and the
# ParametricEQ.txt of every listed headphone from a (sparse) AutoEq git checkout, and writes them
# gzip-compressed into one file: the README text, then per headphone its path (as in the README
# link) and its ParametricEQ.txt, separated by the record separator \x1e.
# The files are read through git (cat-file), not the file system: no trouble with long paths.
# Usage: make_autoeq_data.py <git> <AutoEq checkout> <output file>

import gzip
import os
import re
import subprocess
import sys
from urllib.parse import unquote

LINK = re.compile(r'^- \[(.+)\]\(\./(.+)\)$')


def main():
    git, repo, out = sys.argv[1], sys.argv[2], sys.argv[3]
    cat = subprocess.Popen([git, '-C', repo, 'cat-file', '--batch'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def read(path):
        cat.stdin.write(('HEAD:' + path + '\n').encode('utf-8'))
        cat.stdin.flush()
        header = cat.stdout.readline().decode('utf-8', 'replace').split()
        if len(header) < 3 or header[1] != 'blob':
            return None
        data = cat.stdout.read(int(header[2]))
        cat.stdout.read(1)  # the newline after the content
        return data.decode('utf-8', 'replace')

    readme = read('results/README.md')
    if not readme:
        sys.exit('AutoEq: results/README.md not found')
    records, missing = [], 0
    for line in readme.splitlines():
        m = LINK.match(line.rstrip())
        if not m:
            continue
        path = m.group(2)
        folder = unquote(path)
        name = folder.rsplit('/', 1)[-1]
        text = read('results/' + folder + '/' + name + ' ParametricEQ.txt')
        if not text or 'Filter' not in text:
            missing += 1
            continue
        records.append(path + '\n' + text)
    cat.stdin.close()
    cat.wait()
    if len(records) < 1000:
        sys.exit(f'AutoEq: only {len(records)} profiles found')
    with gzip.open(out, 'wb', compresslevel=9) as f:
        f.write('\x1e'.join([readme] + records).encode('utf-8'))
    print(f'AutoEq: {len(records)} profiles built in ({missing} listed without a profile), '
          f'{os.path.getsize(out) // 1024} KB')


if __name__ == '__main__':
    main()
