#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Audit OpenBGI headless replay evidence without declaring visual/gameplay success."""
import argparse
import hashlib
import json
from pathlib import Path
import re


SUMMARY = re.compile(rb'^headless: (stopped|the run ended) after (\d+) ms \((\d+) frames, (\d+) presented\), exit code (\d+); (\d+) pictures\s*$', re.M)
VM_ERROR = re.compile(rb'^\[Error!!\]', re.M)
VM_IP = re.compile(rb'IP \[ Thread : \$([0-9A-Fa-f]+) / Program : \$([0-9A-Fa-f]+) \] , Instruction No\. \[ \$([0-9A-Fa-f]+) \]')
CAPTURE = re.compile(r'[0-9]{9}\.png')
LABEL = re.compile(r'[A-Za-z0-9_.-]{1,80}')
PNG_MAGIC = b'\x89PNG\r\n\x1a\n'
MAX_LOG = 8 * 1024 * 1024
MAX_CAPTURE = 32 * 1024 * 1024
MAX_CAPTURES = 4096


def bounded(path, maximum):
    with path.open('rb') as stream:
        data = stream.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError('artifact exceeds size limit: ' + path.name)
    return data


def digest(data):
    return hashlib.sha256(data).hexdigest()


def audit(label, directory):
    if not LABEL.fullmatch(label):
        raise ValueError('case label must be a short ASCII identifier')
    directory = Path(directory).resolve(strict=True)
    log = bounded(directory / 'run.log', MAX_LOG)
    statuses = SUMMARY.findall(log)
    code_file = directory / 'end.code'
    code = None
    if code_file.exists():
        raw_code = bounded(code_file, 32).strip()
        if not re.fullmatch(rb'\d{1,3}', raw_code) or int(raw_code) > 255:
            raise ValueError('invalid end.code')
        code = int(raw_code)
    captures = []
    invalid = 0
    for path in directory.iterdir():
        if not CAPTURE.fullmatch(path.name):
            continue
        if len(captures) + invalid >= MAX_CAPTURES:
            raise ValueError('capture count exceeds limit')
        if not path.is_file() or path.is_symlink():
            invalid += 1
            continue
        png = bounded(path, MAX_CAPTURE)
        # This is only artifact integrity, not decoded image verification.
        if not png.startswith(PNG_MAGIC) or len(png) <= len(PNG_MAGIC):
            invalid += 1
            continue
        captures.append({'timeMs': int(path.stem), 'sha256': digest(png), 'bytes': len(png)})
    captures.sort(key=lambda row: row['timeMs'])
    failure = None
    if VM_ERROR.search(log):
        loc = VM_IP.search(log, VM_ERROR.search(log).start())
        failure = {'kind': 'vm-error'}
        if loc:
            thread, program, opcode = [int(x, 16) for x in loc.groups()]
            if 0 <= opcode <= 0xffff and max(thread, program) <= 0xffffffff:
                failure.update(threadOffset=thread, programOffset=program, opcode=opcode)
    summary = None
    if len(statuses) == 1:
        mode, elapsed, frames, presented, exit_code, pictures = statuses[0]
        summary = dict(reason=mode.decode('ascii'), elapsedMs=int(elapsed), frames=int(frames),
                       presented=int(presented), exitCode=int(exit_code), pictures=int(pictures))
    if failure:
        state = 'vm-error'
    elif code not in (None, 0) or (summary and summary['exitCode'] != 0):
        state = 'process-error'
    elif code is None or summary is None:
        state = 'incomplete'
    elif invalid or summary['pictures'] != len(captures):
        state = 'capture-mismatch'
    elif not summary['presented'] or not captures:
        state = 'no-frame-evidence'
    elif summary['reason'] != 'stopped':
        state = 'ended-with-frame-evidence'
    else:
        state = 'time-limit-with-frame-evidence'
    targets = directory / 'targets.txt'
    return {'case': label, 'state': state, 'exitCode': code, 'summary': summary,
            'vmFailure': failure, 'logSha256': digest(log),
            'targetsSha256': digest(bounded(targets, MAX_LOG)) if targets.is_file() else None,
            'captures': captures, 'invalidCaptures': invalid,
            'runtimeStagesVerified': False,
            'limitations': 'The log and artifact inventory do not prove title, dialogue, save/load or device behavior.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--case', nargs=2, metavar=('LABEL', 'DIRECTORY'), action='append', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    labels = [label for label, _ in args.case]
    if len(set(labels)) != len(labels):
        parser.error('duplicate case label')
    try:
        rows = [audit(label, path) for label, path in args.case]
        with args.output.open('x', encoding='utf-8') as stream:
            json.dump({'schema': 'openbgi-headless-replay-audit-v1', 'cases': rows}, stream, indent=2)
            stream.write('\n')
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')


if __name__ == '__main__':
    main()
