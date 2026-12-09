"""Tests for patch_nso.py x18 read/write pruning, consecutive run fusion, and dead-scratch elimination."""
import ast
import struct
import unittest

from dm.tools.tests import test_x18_sysreg as slots

SITE = slots.SITE
PATCH = slots.PATCH_BASE
KEY = slots.KEY_PAGE
TSD = slots.TSD
K18 = slots.SLOT['K18']

scope = dict(slots.scope, patch=bytearray(), fix=[])
functions = {
    'here', 'emit', 'emit_key_addr', 'emit_slot_addr', 'written_w', 'subst', 'sp_delta',
    'x18_rw', 'dead_temps', 'site_plain_run', 'site_plain', 'site_pcrel', 'site_sysreg_read',
}
constants = {
    'SELECT_READS', 'SELECT_WRITES', 'X18_NO_WRITE', 'X18_DST1_FULL', 'X18_DST1_PARTIAL',
    'X18_DST2_FULL', '_RE_X18', '_RE_BRK_X18',
}
nodes: list[ast.stmt] = [
    n for n in slots.tree.body
    if (isinstance(n, ast.FunctionDef) and n.name in functions)
    or (isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id in constants for t in n.targets))
]
exec(compile(ast.Module(body=nodes, type_ignores=[]), str(slots.TOOLS / 'patch_nso.py'), 'exec'), scope)


def dis_one(word, addr=SITE):
    return scope['dis'](word, addr)


def emit_run(words, dead=()):
    scope['patch'].clear()
    scope['fix'].clear()
    ins_list = [dis_one(w, SITE + 4 * i) for i, w in enumerate(words)]
    st, info = scope['site_plain_run'](ins_list, dead)
    return st, bytes(scope['patch']), info


class ClassifyRW(unittest.TestCase):
    def test_read_only(self):
        # cmp x18, #0; str x18, [x0]; add x0, x18, #8; ldr x0, [x18, #16]; mov x0, x18
        for w in (0xF100025F, 0xF9000012, 0x91002240, 0xF9400A40, 0xAA1203E0):
            r, wr = scope['x18_rw'](dis_one(w))
            self.assertEqual((r, wr), (True, False), f'{w:#010x}')

    def test_write_only(self):
        # mov x18, x0; mov w18, w0; movz x18, #1; adds w18, w0, #1; ldr x18, [x0, #8]; ldp x18, x19, [x0]
        for w in (0xAA0003F2, 0x2A0003F2, 0xD2800032, 0x31000412, 0xF9400412, 0xA9404C12):
            r, wr = scope['x18_rw'](dis_one(w))
            self.assertEqual((r, wr), (False, True), f'{w:#010x}')

    def test_read_write(self):
        # add x18, x18, #1; movk x18, #1, lsl #16; ldr x18, [x18, #8]; ldr x0, [x18], #8; str x0, [x18, #8]!
        for w in (0x91000652, 0xF2A00032, 0xF9400652, 0xF8408640, 0xF8008E40):
            r, wr = scope['x18_rw'](dis_one(w))
            self.assertEqual((r, wr), (True, True), f'{w:#010x}')


class TrampolineCodegen(unittest.TestCase):
    def test_read_only_skips_store_and_dead2_skips_spill(self):
        # add x0, x18, #8 with two dead temps (x9, x10): no stp/ldp and no str back to K18
        _, code, info = emit_run([0x91002240], dead=(9, 10))
        self.assertEqual(info, (True, False, 0))
        mnems = [i.mnemonic for i in slots.md.disasm(code, PATCH)]
        self.assertNotIn('stp', mnems)
        self.assertNotIn('ldp', mnems)
        self.assertNotIn('str', mnems)
        self.assertIn('ldr', mnems)

    def test_write_only_skips_k18_load(self):
        # adds w18, w0, #1 with two dead temps: no K18 load (only key-page ldr), writes K18 back
        _, code, info = emit_run([0x31000412], dead=(9, 10))
        self.assertEqual(info, (False, True, 0))
        ins = list(slots.md.disasm(code, PATCH))
        self.assertEqual(sum(1 for i in ins if i.mnemonic == 'ldr'), 1)   # only the KEY_PAGE load
        self.assertEqual(sum(1 for i in ins if i.mnemonic == 'str'), 1)

    def test_mov_from_x18_fast_path(self):
        # mov x0, x18 with one dead temp x9: zero stack spills, direct load into x0
        _, code, info = emit_run([0xAA1203E0], dead=(9,))
        self.assertEqual(info, 'mov_dead')
        mnems = [i.mnemonic for i in slots.md.disasm(code, PATCH)]
        self.assertEqual(mnems, ['mrs', 'adrp', 'ldr', 'add', 'ldr', 'b'])

    def test_fused_run_prunes_dead_load_and_branches_past_run(self):
        # Run: mov x18, x0; add x18, x18, #4; str x18, [x1] -> write before read, so 0 K18 load, 1 K18 store, 1 branch to SITE + 12
        _, code, info = emit_run([0xAA0003F2, 0x91001252, 0xF9000032], dead=(9, 10))
        self.assertEqual(info, (False, True, 0))
        ins = list(slots.md.disasm(code, PATCH))
        self.assertEqual(sum(1 for i in ins if i.mnemonic == 'mrs'), 1)
        self.assertEqual(sum(1 for i in ins if i.mnemonic == 'ldr'), 1)   # key page only
        self.assertEqual(sum(1 for i in ins if i.mnemonic == 'str'), 2)   # guest str + K18 store
        self.assertEqual((ins[-1].mnemonic, ins[-1].operands[0].imm), ('b', SITE + 12))

    def test_sysreg_read_dead_temp_skips_redzone(self):
        scope['patch'].clear()
        scope['fix'].clear()
        ins = dis_one(slots.MRS_TPIDR | 0)
        scope['site_sysreg_read'](ins, 'KTLS', dead=9)
        mnems = [i.mnemonic for i in slots.md.disasm(bytes(scope['patch']), PATCH)]
        self.assertEqual(mnems, ['mrs', 'adrp', 'ldr', 'add', 'ldr', 'b'])


if __name__ == '__main__':
    unittest.main()
