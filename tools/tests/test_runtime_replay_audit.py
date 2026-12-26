# SPDX-License-Identifier: GPL-2.0-only
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('replay_audit', Path(__file__).resolve().parents[1] / 'runtime_replay_audit.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ReplayAuditTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name)

    def write(self, text, code='0', frames=0, invalid=False):
        (self.path / 'run.log').write_bytes(text)
        if code is not None:
            (self.path / 'end.code').write_text(code)
        for i in range(frames):
            (self.path / f'{i:09}.png').write_bytes(module.PNG_MAGIC + b'fixture')
        if invalid:
            (self.path / '000000999.png').write_bytes(b'invalid')
        return module.audit('fixture', self.path)

    def test_vm_error_has_priority_over_exit_zero(self):
        result = self.write(b'[Error!!] Thread No. [ 1 ] , Program [ private._bp ]\nIP [ Thread : $00002F3D / Program : $0000045D ] , Instruction No. [ $A009 ]\nAn invalid sound-effect number [ 78 ] was specified\nheadless: the run ended after 1017 ms (1004 frames, 1 presented), exit code 0; 0 pictures\n')
        self.assertEqual(result['state'], 'vm-error')
        self.assertEqual(result['vmFailure'], {'kind': 'vm-error', 'threadOffset': 0x2f3d, 'programOffset': 0x45d, 'opcode': 0xa009})
        self.assertNotIn('private._bp', str(result))
        self.assertFalse(result['runtimeStagesVerified'])

    def test_frames_not_success(self):
        result = self.write(b'headless: stopped after 60001 ms (18620 frames, 1651 presented), exit code 0; 2 pictures\n', frames=2)
        self.assertEqual(result['state'], 'time-limit-with-frame-evidence')
        self.assertEqual(len(result['captures']), 2)
        self.assertFalse(result['runtimeStagesVerified'])

    def test_early_end_separate(self):
        result = self.write(b'headless: the run ended after 1004 ms (1004 frames, 1 presented), exit code 0; 1 pictures\n', frames=1)
        self.assertEqual(result['state'], 'ended-with-frame-evidence')

    def test_capture_mismatch(self):
        result = self.write(b'headless: stopped after 10000 ms (20 frames, 2 presented), exit code 0; 2 pictures\n', frames=1)
        self.assertEqual(result['state'], 'capture-mismatch')

    def test_invalid_capture(self):
        result = self.write(b'headless: stopped after 10000 ms (20 frames, 2 presented), exit code 0; 1 pictures\n', frames=1, invalid=True)
        self.assertEqual(result['state'], 'capture-mismatch')
        self.assertEqual(result['invalidCaptures'], 1)

    def test_no_frame_evidence(self):
        result = self.write(b'headless: the run ended after 1004 ms (1004 frames, 0 presented), exit code 0; 0 pictures\n')
        self.assertEqual(result['state'], 'no-frame-evidence')

    def test_missing_end_code(self):
        result = self.write(b'headless: stopped after 10000 ms (10 frames, 2 presented), exit code 0; 0 pictures\n', code=None)
        self.assertEqual(result['state'], 'incomplete')

    def test_process_error(self):
        result = self.write(b'crashed\n', code='139')
        self.assertEqual(result['state'], 'process-error')

    def test_duplicate_summaries_are_incomplete(self):
        line = b'headless: stopped after 10000 ms (20 frames, 2 presented), exit code 0; 0 pictures\n'
        self.assertEqual(self.write(line * 2)['state'], 'incomplete')

    def test_invalid_label(self):
        with self.assertRaises(ValueError):
            module.audit('../personal/path', self.path)


if __name__ == '__main__':
    unittest.main()
