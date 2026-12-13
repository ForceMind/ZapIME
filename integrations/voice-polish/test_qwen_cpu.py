# SPDX-License-Identifier: GPL-3.0-only
import unittest
from pathlib import Path
import qwen_cpu as cpu


class Contract(unittest.TestCase):
    def test_integrity(self):
        rows, pin = cpu.evaluation.corpus_with_pin()
        self.assertEqual(pin, cpu.PIN)
        self.assertEqual(len(rows), 24)
        with self.assertRaises(ValueError):
            cpu.verify(Path(__file__))

    def test_completion_boundary(self):
        raw = '明天不要取消。'
        prefix = cpu.prompt(raw).encode()
        self.assertEqual(cpu.completion(prefix, prefix + raw.encode()), raw)
        for bad in [b'', prefix, prefix+b'<think>', prefix+b'<|im_end|>', prefix+b'x'*4097, prefix+b'\xff']:
            with self.assertRaises(ValueError):
                cpu.completion(prefix, bad)


if __name__ == '__main__':
    unittest.main()
