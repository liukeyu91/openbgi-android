#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('matrix', Path(__file__).resolve().parents[1] / 'compatibility_matrix.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class MatrixTests(unittest.TestCase):
    def fixture(self):
        return {'schema': 'openbgi-capability-replay-v1', 'core': 'openbgi-android/static',
                'runtimeVerified': False, 'selectionApplied': False,
                'patch': '', 'analyzerSha256': 'a' * 64,
                'inputs': [{'sha256': 'b' * 64, 'bytes': 18}],
                'coverage': {'budgetLimited': False, 'inventoryCount': 1, 'retained': 1,
                             'readFailures': 0, 'unreadableEntries': 0},
                'replays': [{'baseProfile': '1.680', 'overrides': {}, 'repeatEquivalent': True,
                             'structurallyComplete': True, 'result': {'programs': [
                                 {'analyzable': True, 'instructions': 1, 'problems': 0,
                                  'issueTotal': 0, 'issues': [], 'evidenceTotal': 0, 'evidence': []}]}}]}

    def replay(self, report):
        return module.matrix([('edition', 'CN', report, 'c' * 64)])['rows'][0]['staticReplays'][0]

    def test_static_cannot_promote_runtime(self):
        report = self.fixture()
        report['coverage']['budgetLimited'] = True
        data = module.matrix([('edition', 'CN', report, 'c' * 64)])
        self.assertEqual(len(data['rows']), 2)
        self.assertEqual(data['rows'][0]['staticReplays'][0]['staticStatus'], 'partial')
        for row in data['rows']:
            self.assertTrue(all(x['status'] == 'pending' and x['evidence'] is None for x in row['runtime'].values()))
        self.assertEqual(data['rows'][1]['staticReplays'], [])

    def test_distinct_languages_and_duplicate_rejected(self):
        report = self.fixture()
        self.assertEqual(len(module.matrix([('edition', 'CN', report, 'a'), ('edition', 'TC', report, 'b')])['rows']), 4)
        with self.assertRaises(ValueError):
            module.matrix([('edition', 'CN', report, 'a'), ('edition', 'CN', report, 'b')])

    def test_failure_keeps_offset(self):
        report = self.fixture()
        p = report['replays'][0]['result']['programs'][0]
        p['issues'] = [{'opcode': 0x8060, 'offset': 482, 'kind': 4}]
        p['issueTotal'] = 1
        replay = self.replay(report)
        self.assertEqual(replay['staticStatus'], 'findings')
        self.assertEqual(replay['failures'][0]['issues'][0]['offset'], 482)

    def test_offline_se_finding_does_not_promote_runtime(self):
        report = self.fixture()
        program = report['replays'][0]['result']['programs'][0]
        program.update(issueTotal=1, issues=[{'kind': 5, 'opcode': 0xa009, 'offset': 0x45d}],
                       evidenceTotal=1, evidence=[{'kind': 4, 'opcode': 0xa009, 'offset': 0x45d,
                                                  'value': 78, 'aux': 64, 'confidence': 1}])
        row = module.matrix([('edition', 'CN', report, 'c' * 64)])['rows'][0]
        self.assertEqual(row['staticReplays'][0]['staticStatus'], 'findings')
        self.assertTrue(all(x['status'] == 'pending' and x['evidence'] is None for x in row['runtime'].values()))

    def test_markdown_distinguishes_independent_capability_axes(self):
        report = self.fixture()
        base = report['replays'][0]
        report['replays'].extend([dict(base, overrides={'screenModes': 16}), dict(base, overrides={'seSlots': 128})])
        text = module.markdown(module.matrix([('edition', 'CN', report, 'c' * 64)]))
        self.assertIn('screenModes=16', text)
        self.assertIn('seSlots=128', text)

    def test_complete_clean_report_and_optional_structure_flag(self):
        report = self.fixture()
        self.assertEqual(self.replay(report)['staticStatus'], 'pass')
        del report['replays'][0]['structurallyComplete']
        self.assertEqual(self.replay(report)['staticStatus'], 'pass')

    def test_structure_contradictions_rejected(self):
        for declared, instructions, analyzable, problems, issues in (
                (False, 1, True, 0, []), (True, 0, True, 0, []),
                (True, 1, False, 0, []), (True, 1, True, 1, []),
                (True, 1, True, 0, [{'kind': 2, 'opcode': 1, 'offset': 0}])):
            with self.subTest(declared=declared, instructions=instructions, analyzable=analyzable, problems=problems, issues=issues):
                report = self.fixture()
                r = report['replays'][0]
                r['structurallyComplete'] = declared
                r['result']['programs'][0].update(instructions=instructions, analyzable=analyzable,
                                                problems=problems, issues=issues, issueTotal=len(issues))
                with self.assertRaisesRegex(ValueError, 'structurallyComplete contradicts'):
                    self.replay(report)

    def test_result_identity_contradictions_rejected(self):
        for key, value in (('core', 'other'), ('baseProfile', 'other'), ('overrides', {'screenModes': 16})):
            report = self.fixture()
            report['replays'][0]['result'][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.replay(report)
        report = self.fixture()
        report['replays'][0]['result']['programs'][0]['size'] = 19
        with self.assertRaisesRegex(ValueError, 'size does not match'):
            self.replay(report)

    def test_zero_instructions_never_passes(self):
        report = self.fixture()
        r = report['replays'][0]
        r['result']['programs'][0]['instructions'] = 0
        r['structurallyComplete'] = False
        self.assertEqual(self.replay(report)['staticStatus'], 'partial')
        self.assertEqual(self.replay(report)['failures'][0]['instructions'], 0)
        del r['structurallyComplete']
        self.assertEqual(self.replay(report)['staticStatus'], 'partial')

    def test_lost_input_rejected(self):
        for programs in ([], self.fixture()['replays'][0]['result']['programs'] * 2):
            report = self.fixture()
            report['replays'][0]['result']['programs'] = programs
            with self.assertRaisesRegex(ValueError, 'count must equal inputs'):
                self.replay(report)

    def test_omitted_damaged_inventory_entry_is_partial(self):
        for changes in ({'inventoryCount': 2}, {'readFailures': 1}, {'unreadableEntries': 1}, {'skipped': 1}):
            with self.subTest(changes=changes):
                report = self.fixture()
                report['coverage'].update(changes)
                self.assertEqual(self.replay(report)['staticStatus'], 'partial')
        report = self.fixture()
        report['inputs'].append(dict(report['inputs'][0]))
        report['coverage'].update(inventoryCount=2, retained=2)
        program = copy.deepcopy(report['replays'][0]['result']['programs'][0])
        program.update(analyzable=False, instructions=0)
        report['replays'][0]['result']['programs'].append(program)
        report['replays'][0]['structurallyComplete'] = False
        self.assertEqual(self.replay(report)['staticStatus'], 'partial')

    def test_truncated_issues_and_evidence_are_partial(self):
        for key in ('issueTotal', 'evidenceTotal', 'count', 'evidenceCount'):
            with self.subTest(key=key):
                report = self.fixture()
                report['replays'][0]['result']['programs'][0][key] = 1
                if key == 'issueTotal':
                    report['replays'][0]['structurallyComplete'] = False
                self.assertEqual(self.replay(report)['staticStatus'], 'partial')

    def test_bad_counts_are_rejected(self):
        for value in (-1, True, 1.5, float('inf'), float('nan'), '1', None):
            for key in ('instructions', 'problems', 'issueTotal', 'evidenceTotal', 'codeReads', 'size', 'count', 'evidenceCount'):
                with self.subTest(value=value, key=key):
                    report = self.fixture()
                    report['replays'][0]['result']['programs'][0][key] = value
                    with self.assertRaises(ValueError):
                        self.replay(report)
            for key in ('inventoryCount', 'retained', 'readFailures', 'unreadableEntries', 'skipped', 'attempts', 'acquiredBytes'):
                with self.subTest(value=value, coverage=key):
                    report = self.fixture()
                    report['coverage'][key] = value
                    with self.assertRaises(ValueError):
                        self.replay(report)
            report = self.fixture()
            report['inputs'][0]['bytes'] = value
            with self.assertRaises(ValueError):
                self.replay(report)

    def test_invalid_identity_flags_and_shapes_rejected(self):
        changes = [('schema', 'wrong'), ('core', 'wrong'), ('inputs', []),
                   ('inputs', self.fixture()['inputs'] * 33), ('replays', []),
                   ('runtimeVerified', 0), ('runtimeVerified', True), ('selectionApplied', None),
                   ('selectionApplied', ''), ('analyzerSha256', 'g' * 64)]
        for key, value in changes:
            report = self.fixture()
            report[key] = value
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                self.replay(report)
        for value in ('g' * 64, 'b' * 63, 123, None):
            report = self.fixture()
            report['inputs'][0]['sha256'] = value
            with self.assertRaises(ValueError):
                self.replay(report)
        for key, value in (('repeatEquivalent', False), ('repeatEquivalent', 1), ('structurallyComplete', 1)):
            report = self.fixture()
            report['replays'][0][key] = value
            with self.assertRaises(ValueError):
                self.replay(report)
        report = self.fixture()
        report['replays'][0]['result']['programs'][0]['analyzable'] = 1
        with self.assertRaises(ValueError):
            self.replay(report)
        for changes in ({'inventoryCount': 0}, {'retained': 0}, {'retained': 2}):
            report = self.fixture()
            report['coverage'].update(changes)
            with self.assertRaises(ValueError):
                self.replay(report)
        for value in (None, [], 'report'):
            with self.assertRaises(ValueError):
                self.replay(value)

    def test_issue_fields_and_totals_rejected(self):
        for key, values in (('kind', (0, 6, True, -1)), ('opcode', (-1, True, 2 ** 32)),
                            ('offset', (-1, True, 2 ** 32))):
            for value in values:
                report = self.fixture()
                p = report['replays'][0]['result']['programs'][0]
                p.update(issueTotal=1, issues=[{'kind': 4, 'opcode': 1, 'offset': 0}])
                p['issues'][0][key] = value
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    self.replay(report)
        for key, entries in (('issues', [{'kind': 4, 'opcode': 1, 'offset': 0}]), ('evidence', [{}])):
            report = self.fixture()
            report['replays'][0]['result']['programs'][0][key] = entries
            with self.assertRaisesRegex(ValueError, 'totals must cover'):
                self.replay(report)

    def test_missing_fields_have_value_errors(self):
        report = self.fixture()
        objects = [report, report['inputs'][0], report['coverage'], report['replays'][0],
                   report['replays'][0]['result'], report['replays'][0]['result']['programs'][0]]
        optional = {'patch', 'structurallyComplete', 'unreadableEntries'}
        for obj in objects:
            for key in list(obj):
                if key in optional:
                    continue
                value = obj.pop(key)
                try:
                    with self.subTest(key=key), self.assertRaises(ValueError):
                        self.replay(report)
                finally:
                    obj[key] = value

    def test_cli_invalid_report_does_not_write_outputs_or_traceback(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, output, md = root / 'replay.json', root / 'matrix.json', root / 'matrix.md'
            report = self.fixture()
            del report['inputs']
            source.write_text(json.dumps(report), encoding='utf-8')
            run = subprocess.run([sys.executable, str(Path(module.__file__)), '--replay', 'edition', 'CN',
                                  str(source), '--output', str(output), '--markdown', str(md)],
                                 capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            self.assertIn('report.inputs is required', run.stderr)
            self.assertNotIn('Traceback', run.stderr)
            self.assertFalse(output.exists())
            self.assertFalse(md.exists())
            source.write_text(json.dumps(self.fixture()), encoding='utf-8')
            md.write_text('existing', encoding='utf-8')
            run = subprocess.run([sys.executable, str(Path(module.__file__)), '--replay', 'edition', 'CN',
                                  str(source), '--output', str(output), '--markdown', str(md)],
                                 capture_output=True, text=True)
            self.assertEqual(run.returncode, 1)
            self.assertFalse(output.exists())
            self.assertEqual(md.read_text(encoding='utf-8'), 'existing')

    def test_four_existing_real_output_replays(self):
        # This optional integration check uses private local replay reports;
        # public CI and source archives must not require or bundle them.
        outputs = next((parent / 'outputs' / 'p5-replay-2026-12-05'
                        for parent in Path(__file__).resolve().parents
                        if (parent / 'outputs' / 'p5-replay-2026-12-05').is_dir()), None)
        if outputs is None:
            self.skipTest('private real-output replay fixtures not supplied')
        for name in ('making', 'cn', 'en', 'tc'):
            path = outputs / (name + '-replay.json')
            with self.subTest(report=name):
                report, sha = module.load_replay(path)
                self.assertEqual(len(sha), 64)
                before = copy.deepcopy(report)
                data = module.matrix([(name, name, report, sha)])
                self.assertEqual(report, before)
                self.assertEqual(len(data['rows']), 2)
                self.assertTrue(all(r['staticStatus'] != 'pass' for r in data['rows'][0]['staticReplays']))
                self.assertTrue(all(r['retainedPrograms'] == len(report['inputs']) for r in data['rows'][0]['staticReplays']))


if __name__ == '__main__':
    unittest.main()
