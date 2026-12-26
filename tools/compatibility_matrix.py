#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a conservative compatibility matrix from digest-identified replay reports."""
import argparse
import hashlib
import json
from pathlib import Path
import re

STAGES = ('title', 'body', 'keyScene', 'saveExisting', 'loadExisting', 'saveNew', 'loadNew', 'completion')


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def object_value(value, name):
    if not isinstance(value, dict):
        raise ValueError(name + ' must be an object')
    return value


def required(obj, key, name):
    if key not in obj:
        raise ValueError(name + '.' + key + ' is required')
    return obj[key]


def count(value, name, maximum=None):
    if type(value) is not int or value < 0 or (maximum is not None and value > maximum):
        raise ValueError(name + ' must be a nonnegative integer' +
                         ('' if maximum is None else ' <= ' + str(maximum)))
    return value


def boolean(value, name):
    if type(value) is not bool:
        raise ValueError(name + ' must be a boolean')
    return value


def array(value, name):
    if not isinstance(value, list):
        raise ValueError(name + ' must be an array')
    return value


def sha256(value, name):
    if not isinstance(value, str) or re.fullmatch(r'[0-9a-fA-F]{64}', value) is None:
        raise ValueError(name + ' must be 64 hexadecimal characters')


def structurally_complete(programs):
    # Keep the replay producer's definition, including unsupported-opcode kind 2.
    return bool(programs) and all(
        p['analyzable'] and p['instructions'] > 0 and not p['problems'] and
        p['issueTotal'] == len(p['issues']) and
        all(i['kind'] in (1, 3, 4, 5) for i in p['issues']) for p in programs)


def validate_replay(report):
    object_value(report, 'report')
    if report.get('schema') != 'openbgi-capability-replay-v1' or report.get('core') != 'openbgi-android/static':
        raise ValueError('unsupported replay schema/core')
    for key in ('runtimeVerified', 'selectionApplied'):
        if required(report, key, 'report') is not False:
            raise ValueError('report.' + key + ' must be false for offline import')
    sha256(required(report, 'analyzerSha256', 'report'), 'report.analyzerSha256')
    if 'patch' in report and not isinstance(report['patch'], str):
        raise ValueError('report.patch must be a string')
    inputs = array(required(report, 'inputs', 'report'), 'report.inputs')
    if not 1 <= len(inputs) <= 32:
        raise ValueError('report.inputs needs 1..32 entries')
    for i, entry in enumerate(inputs):
        name = 'report.inputs[' + str(i) + ']'
        object_value(entry, name)
        sha256(required(entry, 'sha256', name), name + '.sha256')
        count(required(entry, 'bytes', name), name + '.bytes')
    coverage = object_value(required(report, 'coverage', 'report'), 'report.coverage')
    for key in ('inventoryCount', 'retained', 'readFailures'):
        count(required(coverage, key, 'report.coverage'), 'report.coverage.' + key)
    boolean(required(coverage, 'budgetLimited', 'report.coverage'), 'report.coverage.budgetLimited')
    for key in ('attempts', 'acquiredBytes', 'unreadableEntries', 'skipped'):
        if key in coverage:
            count(coverage[key], 'report.coverage.' + key)
    if coverage['retained'] != len(inputs) or coverage['inventoryCount'] < coverage['retained']:
        raise ValueError('coverage requires inventoryCount >= retained == inputs count')
    replays = array(required(report, 'replays', 'report'), 'report.replays')
    if not replays:
        raise ValueError('report.replays must not be empty')
    for r, replay in enumerate(replays):
        name = 'report.replays[' + str(r) + ']'
        object_value(replay, name)
        profile = required(replay, 'baseProfile', name)
        if not isinstance(profile, str) or not profile:
            raise ValueError(name + '.baseProfile must be a nonempty string')
        object_value(required(replay, 'overrides', name), name + '.overrides')
        if required(replay, 'repeatEquivalent', name) is not True:
            raise ValueError(name + '.repeatEquivalent must be true')
        result = object_value(required(replay, 'result', name), name + '.result')
        if 'core' in result and result['core'] != report['core']:
            raise ValueError(name + '.result.core does not match replay core')
        for key in ('baseProfile', 'overrides'):
            if key in result and result[key] != replay[key]:
                raise ValueError(name + '.result.' + key + ' contradicts replay')
        programs = array(required(result, 'programs', name + '.result'), name + '.result.programs')
        if len(programs) != len(inputs):
            raise ValueError(name + '.result.programs count must equal inputs count')
        for p, program in enumerate(programs):
            pname = name + '.result.programs[' + str(p) + ']'
            object_value(program, pname)
            boolean(required(program, 'analyzable', pname), pname + '.analyzable')
            for key in ('instructions', 'problems', 'issueTotal', 'evidenceTotal'):
                count(required(program, key, pname), pname + '.' + key)
            for key in ('size', 'codeReads', 'count', 'evidenceCount'):
                if key in program:
                    count(program[key], pname + '.' + key)
            if 'size' in program and program['size'] != inputs[p]['bytes']:
                raise ValueError(pname + '.size does not match input bytes')
            issues = array(required(program, 'issues', pname), pname + '.issues')
            evidence = array(required(program, 'evidence', pname), pname + '.evidence')
            if program['issueTotal'] < len(issues) or program['evidenceTotal'] < len(evidence):
                raise ValueError(pname + ' totals must cover retained issues/evidence')
            for issue in issues:
                object_value(issue, pname + '.issues entry')
                kind = count(required(issue, 'kind', pname + '.issues entry'), pname + '.issues.kind', 5)
                if kind < 1:
                    raise ValueError(pname + '.issues.kind must be 1..5')
                for key in ('opcode', 'offset'):
                    count(required(issue, key, pname + '.issues entry'), pname + '.issues.' + key, 0xffffffff)
        complete = structurally_complete(programs)
        if 'structurallyComplete' in replay:
            if boolean(replay['structurallyComplete'], name + '.structurallyComplete') != complete:
                raise ValueError(name + '.structurallyComplete contradicts result')
    return report


def load_replay(path):
    raw = path.read_bytes()
    if len(raw) > 16 * 1024 * 1024:
        raise ValueError('replay report too large')
    try:
        report = json.loads(raw)
    except (ValueError, UnicodeError) as error:
        raise ValueError('invalid replay JSON: ' + str(error)) from None
    validate_replay(report)
    return report, digest(raw)


def matrix(reports):
    rows = []
    seen = set()
    for edition, language, report, sha in reports:
        validate_replay(report)
        key = (edition, language, report.get('patch', ''))
        if key in seen:
            raise ValueError('duplicate edition/language/patch observation')
        seen.add(key)
        inputs = [{'sha256': p['sha256'], 'bytes': p['bytes']} for p in report['inputs']]
        replay_rows = []
        for replay in report['replays']:
            programs = replay['result']['programs']
            checked = sum(bool(p['analyzable']) for p in programs)
            findings = sum(p['issueTotal'] for p in programs)
            problems = sum(p['problems'] for p in programs)
            coverage = report['coverage']
            limited = bool(coverage['budgetLimited'] or coverage['readFailures'] or
                           coverage.get('unreadableEntries', 0) or coverage.get('skipped', 0) or
                           coverage['inventoryCount'] > coverage['retained'] or
                           not structurally_complete(programs) or
                           any(p['evidenceTotal'] != len(p['evidence']) or
                               p.get('count', len(p['issues'])) != len(p['issues']) or
                               p.get('evidenceCount', len(p['evidence'])) != len(p['evidence'])
                               for p in programs))
            status = 'unavailable' if checked == 0 else 'partial' if limited else 'findings' if findings or problems else 'pass'
            replay_rows.append({'profile': replay['baseProfile'], 'overrides': replay['overrides'],
                                'staticStatus': status, 'checked': checked, 'retainedPrograms': len(programs),
                                'findings': findings, 'decodeProblems': problems,
                                'repeatEquivalent': replay['repeatEquivalent'],
                                'failures': [{'sampleSha256': report['inputs'][i]['sha256'],
                                              'analyzable': p['analyzable'], 'decodeProblems': p['problems'],
                                              'instructions': p['instructions'], 'issues': p['issues']}
                                             for i, p in enumerate(programs) if not p['analyzable'] or not p['instructions'] or p['problems'] or p['issues']]})
        for core in ('openbgi-android', 'openbgi-upstream-1.1'):
            rows.append({'edition': edition, 'languageResources': language, 'patch': report.get('patch', '') or 'none-in-fixture',
                         'core': core, 'encoding': 'not-runtime-verified',
                         'buildIdentity': {'analyzerSha256': report['analyzerSha256']} if core == 'openbgi-android' else {},
                         'authority': 'host-static-replay' if core == 'openbgi-android' else 'no-same-input-runtime-evidence',
                         'evidenceSha256': sha, 'inputIdentities': inputs,
                         'staticReplays': replay_rows if core == 'openbgi-android' else [],
                         'coverage': report.get('coverage', {}) if core == 'openbgi-android' else {},
                         'runtime': {stage: {'status': 'pending', 'evidence': None} for stage in STAGES},
                         'failure': None})
    return {'schema': 'openbgi-compatibility-matrix-v1', 'rows': rows,
            'rules': ['One row is edition × language resources × patch × core.',
                      'Static results never imply title/body/scene/save/load success.',
                      'Completion requires explicit runtime evidence; pending fields remain empty.',
                      'Fixture patch=none does not prove an original installation had no patches.']}


def markdown(data):
    lines = ['# OpenBGI compatibility matrix', '',
             '| Edition | Language | Core | Static | Title / body / scene | Existing save / load | New save / load | Completion |',
             '|---|---|---|---|---|---|---|---|']
    for row in data['rows']:
        status = ', '.join(x['profile'] + (' + ' + ', '.join(f'{key}={value}' for key, value in sorted(x['overrides'].items())) if x['overrides'] else '') + ': ' + x['staticStatus'] for x in row['staticReplays']) or 'not observed'
        safe = lambda value: str(value).replace('|', '\\|').replace('\n', ' ')
        lines.append('| ' + ' | '.join(map(safe, (row['edition'], row['languageResources'], row['core'], status,
                                                   'pending', 'pending', 'pending', 'pending'))) + ' |')
    lines += ['', 'Static results are host observations over retained scripts. All device runtime stages remain pending.', '']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--replay', action='append', nargs=3, metavar=('EDITION', 'LANGUAGE', 'PATH'), required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--markdown', required=True)
    args = parser.parse_args()
    try:
        items = []
        for edition, language, path in args.replay:
            report, sha = load_replay(Path(path))
            items.append((edition, language, report, sha))
        data = matrix(items)
        json_text = json.dumps(data, ensure_ascii=False, indent=2, sort_keys=True) + '\n'
        markdown_text = markdown(data)
        destinations = (Path(args.output), Path(args.markdown))
        if destinations[0].resolve() == destinations[1].resolve() or any(p.exists() for p in destinations):
            raise ValueError('output paths must be distinct and must not exist')
        for path in destinations:
            if not path.parent.is_dir():
                raise ValueError('output parent directory does not exist: ' + str(path.parent))
        created = []
        try:
            for path, text in zip(destinations, (json_text, markdown_text)):
                with path.open('x', encoding='utf-8', newline='\n') as out:
                    created.append(path)
                    out.write(text)
        except OSError:
            for path in created:
                path.unlink()
            raise
    except (ValueError, OSError) as error:
        parser.exit(1, 'matrix: ' + str(error) + '\n')


if __name__ == '__main__':
    main()
