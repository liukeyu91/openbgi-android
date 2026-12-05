#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import importlib.util
from pathlib import Path
import unittest
spec = importlib.util.spec_from_file_location('core_map', Path(__file__).resolve().parents[1] / 'profile_core_map.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class CoreMapTests(unittest.TestCase):
    def fixture(self):
        profile = dict.fromkeys(module.FIXED, 0)
        profile.update(dict.fromkeys(module.CAPS, 0))
        profile.update(name='synthetic', generation='1.659', screenWidths=[320], screenHeights=[240],
                       archiveNamesContract='ordinary')
        return profile

    def test_differences_preserved(self):
        a, b = self.fixture(), self.fixture()
        a['richTextMetrics'] = 1
        b['tagShift'] = 28
        result = module.map_profiles({'core': 'openbgi-android/static', 'profiles': [a]},
                                    {'core': 'openbgi-upstream-1.1', 'profiles': [b]})
        row = result['profiles'][0]
        self.assertEqual(row['status'], 'reported-only')
        self.assertEqual(row['capabilities']['richTextMetrics']['status'], 'different-contract')
        self.assertIn('tagShift', row['fixedDifferences'])
        self.assertFalse(row['runtimeVerified'])
        self.assertEqual(result['device']['CP932'], 'pending')

    def test_missing_is_unavailable(self):
        result = module.map_profiles({'core': 'openbgi-android/static', 'profiles': [self.fixture()]},
                                    {'core': 'openbgi-upstream-1.1', 'profiles': []})
        self.assertEqual(result['profiles'][0]['status'], 'unavailable')

    def test_duplicate_and_wrong_core_fail(self):
        a = {'core': 'openbgi-android/static', 'profiles': [self.fixture(), self.fixture()]}
        b = {'core': 'openbgi-upstream-1.1', 'profiles': []}
        with self.assertRaises(ValueError):
            module.map_profiles(a, b)
        with self.assertRaises(ValueError):
            module.map_profiles({'core': 'unknown'}, b)


if __name__ == '__main__':
    unittest.main()
