#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare observed per-core capabilities without changing either core's selection."""
import argparse
import json
import hashlib
from pathlib import Path

FIXED = ('generation', 'compat', 'tagShift', 'tagCode', 'tagData', 'tagHeap',
         'dynFirst', 'dynCount', 'heapLimit', 'bootCode', 'bootData')
CAPS = ('displayModeCount', 'effectiveSeSlots', 'screenWidths', 'screenHeights',
        'richTextMetrics', 'textLayoutQueryReversed', 'spriteBitmapQuery')


def map_profiles(android, upstream):
    if android.get('core') != 'openbgi-android/static' or upstream.get('core') != 'openbgi-upstream-1.1':
        raise ValueError('unexpected core identity')
    left = {p['name']: p for p in android['profiles']}
    right = {p['name']: p for p in upstream['profiles']}
    if len(left) != len(android['profiles']) or len(right) != len(upstream['profiles']):
        raise ValueError('ambiguous profile names')
    rows = []
    for name in sorted(set(left) | set(right)):
        a, b = left.get(name), right.get(name)
        if a is None or b is None:
            rows.append({'profile': name, 'status': 'unavailable', 'android': a, 'upstream': b})
            continue
        fixed = {field: {'android': a[field], 'upstream': b[field]} for field in FIXED if a[field] != b[field]}
        caps = {field: {'android': a[field], 'upstream': b[field],
                        'status': ('observed-equal' if field in ('displayModeCount', 'effectiveSeSlots', 'screenWidths', 'screenHeights')
                                   else 'source-derived-equal') if a[field] == b[field] else 'different-contract'} for field in CAPS}
        rows.append({'profile': name, 'status': 'reported-only', 'fixedDifferences': fixed, 'capabilities': caps,
                     'archiveNamesContract': {'android': 'status-success-zero-fail-one-preserve-out' if a['generation'] == '1.680'
                         else 'always-one-preserve-out-on-failure' if name == '1.659.8' and a['generation'] == '1.659'
                         else 'output-pointer-or-zero-write-zero-on-failure',
                         'upstream': b['archiveNamesContract'], 'authority': 'source-derived'},
                     'upstreamArchiveNamesContract': b['archiveNamesContract'],
                     'runtimeVerified': False})
    return {'schema': 'openbgi-core-capability-map-v1', 'cores': [android['core'], upstream['core']],
            'profiles': rows, 'upstreamSyntheticCases': upstream.get('cases', []),
            'combinationSupport': {'android': 'offline-five-independent-axes',
                                   'upstream': 'named-profiles-only-no-independent-capability-fields'},
            'authority': {'displayAndSe': 'host-executed-observation', 'textSpriteArchive': 'source-derived-contract'},
            'mappingStates': {'displayAndSe': 'reported-effective-values',
                              'independentUpstreamOverrides': 'cannot-represent-with-existing-profile-fields',
                              'upstreamTextSpriteArchiveExecution': 'no-execution-evidence',
                              'deviceRuntime': 'pending'},
            'device': {'android': 'pending', 'upstream': 'pending', 'CP932': 'pending', 'CP950': 'pending',
                       'title': 'pending', 'body': 'pending', 'scene': 'pending', 'save': 'pending', 'load': 'pending'},
            'limitations': ['Equal capability values do not prove identical runtime behavior.',
                            'Upstream text/sprite/archive contracts are source-derived, not executed by this probe.',
                            'No independent upstream override or automatic cross-core selection is applied.']}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--android', required=True)
    p.add_argument('--upstream', required=True)
    p.add_argument('--output', required=True)
    args = p.parse_args()
    android_bytes = Path(args.android).read_bytes()
    upstream_bytes = Path(args.upstream).read_bytes()
    report = map_profiles(json.loads(android_bytes), json.loads(upstream_bytes))
    report['inputSha256'] = {'android': hashlib.sha256(android_bytes).hexdigest(),
                             'upstream': hashlib.sha256(upstream_bytes).hexdigest()}
    with Path(args.output).open('x', encoding='utf-8', newline='\n') as out:
        json.dump(report, out, ensure_ascii=False, indent=2, sort_keys=True)
        out.write('\n')


if __name__ == '__main__':
    main()
