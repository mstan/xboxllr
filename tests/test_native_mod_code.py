"""Authored wrapper and recovered-extent regression; no original game data."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_mod_code import guard_bound_entries,emit,refresh
from native_binding import Binding

class ModCodePreparationTests(unittest.TestCase):
    def test_exact_wrapper_guard_is_idempotent_and_keeps_new_entries(self):
        wrapper='#include "recomp_types.h"\nvoid sub_00011000(void) {\n    native_call();\n}\n'
        guarded,count=guard_bound_entries(wrapper)
        self.assertEqual(count,1)
        self.assertEqual(guard_bound_entries(guarded),(guarded,1))
        binding=Binding.__new__(Binding);binding.manifest={'mod_code':{'version':1}}
        self.assertEqual(binding.mod_wrapper(wrapper),guarded)
        self.assertNotEqual(binding.mod_wrapper(wrapper.replace('native_call()','other_call()')),guarded)
        added=guarded+'void sub_00012000(void) {\n    another_call();\n}\n'
        complete,count=guard_bound_entries(added)
        self.assertEqual(count,2)
        self.assertEqual(complete.count('#include "pilot_mod_entry.h"'),1)
        self.assertEqual(complete.count('PILOT_MOD_BOUND_ENTRY('),2)

    def test_recovered_extents_refresh_range_map_and_hashed_inventory(self):
        with tempfile.TemporaryDirectory() as temporary:
            root=Path(temporary);(root/'gen').mkdir();(root/'disasm').mkdir()
            types='void recomp_trace_enter(const char *name, uint32_t va);\n#define RECOMP_TRACE_ENTER(name, va) recomp_trace_enter((name), (va))'
            (root/'gen/recomp_types.h').write_text(types)
            functions=[dict(start='0x11000',end='0x11006')]
            record=emit(root/'gen',functions)
            (root/'generation.aot-private.json').write_text(json.dumps(dict(mod_code=record)))
            functions += [dict(start='0x12000',end='0x12020')]
            functions[0]['end']='0x11010'
            (root/'disasm/functions.json').write_text(json.dumps(functions))
            refresh(root)
            manifest=json.loads((root/'generation.aot-private.json').read_text())
            self.assertEqual(manifest['mod_code']['functions'],2)
            ranges=(root/'gen/pilot_mod_code.h').read_text()
            self.assertIn('0x00011010u',ranges);self.assertIn('0x00012020u',ranges)
            for name,digest in manifest['files'].items():
                self.assertEqual(hashlib.sha256((root/'gen'/name).read_bytes()).hexdigest(),digest)

if __name__=='__main__':unittest.main()
