"""What Potoo's build hosts and apps use of this engine (potoo/calls.json) is still here."""
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
CALLS = json.loads((REPO / 'potoo/calls.json').read_text())
PACKER = 'scripts/build_ipa_from_nsp.py'


class PotooCalls(unittest.TestCase):
    def test_the_packing_script_takes_every_option(self):
        said = subprocess.run([sys.executable, PACKER, '-h'], cwd=REPO, env=os.environ | {'COLUMNS': '1000'}, capture_output=True, text=True)
        self.assertEqual(said.returncode, 0, said.stderr[-2000:])
        words = set(said.stdout.replace(',', ' ').replace('[', ' ').replace(']', ' ').split())
        self.assertEqual([option for option in CALLS[PACKER] if option not in words], [])

    def test_every_tool_is_there(self):
        self.assertEqual([path for path in CALLS['files'] if not (REPO / path).is_file()], [])

    def test_every_setting_is_there(self):
        known = {line.split('\t')[0] for line in (REPO / 'docs/env_switches.tsv').read_text().splitlines()}
        self.assertEqual([name for name in CALLS['settings'] if name not in known], [])


if __name__ == '__main__':
    unittest.main()
