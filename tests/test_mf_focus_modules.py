# SPDX-License-Identifier: GPL-3.0-only
"""Verification tests for modules/mf-confirm and modules/focus-distance."""
from __future__ import annotations

import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core.pipeline import features, zone
from core.pipeline.resources import areas_for_plan, audit_areas
from core.pipeline.registry import build_plan

REPO_ROOT = Path(__file__).resolve().parent.parent

# FP / SIMD instruction patterns forbidden in Pure-EL1 scalar modules
FP_SIMD_RE = re.compile(r'\b(fadd|fsub|fmul|fdiv|fcmp|fmov|fcvt|scvtf|ucvtf|ld1|st1|movi|dup|uzp|zip|tbl|v[0-9]+\.|[qds][0-9]+)\b')


class MfFocusModuleTests(unittest.TestCase):
    def test_manifests_valid_and_unique_magics(self):
        manifests = zone.load_manifests(REPO_ROOT)
        self.assertIn('mf-confirm', manifests)
        self.assertIn('focus-distance', manifests)
        self.assertEqual(zone.check_manifest(manifests['mf-confirm'], REPO_ROOT / 'modules/mf-confirm'), [])
        self.assertEqual(zone.check_manifest(manifests['focus-distance'], REPO_ROOT / 'modules/focus-distance'), [])
        self.assertEqual(features.check_all(manifests), [])
        self.assertEqual(manifests['mf-confirm']['config']['magic'], 'ZMF1')
        self.assertEqual(manifests['focus-distance']['config']['magic'], 'ZFD1')
        self.assertEqual(
            manifests['mf-confirm']['exports'],
            [
                'z8_mf_confirm_get_state',
                'z8_mf_confirm_overlay_built',
                'z8_mf_confirm_overlay_poll',
                'z8_mf_confirm_overlay_compose_guide',
                'z8_mf_confirm_overlay_compose_sharp',
            ],
        )
        self.assertEqual(
            manifests['mf-confirm']['absent'],
            {
                'z8_mf_confirm_get_state': 0,
                'z8_mf_confirm_overlay_built': 0,
                'z8_mf_confirm_overlay_poll': 0,
                'z8_mf_confirm_overlay_compose_guide': 0,
                'z8_mf_confirm_overlay_compose_sharp': 0,
            },
        )
        self.assertEqual(
            manifests['focus-distance']['exports'],
            [
                'z8_focus_distance_overlay_built',
                'z8_focus_distance_overlay_poll',
                'z8_focus_distance_overlay_compose',
            ],
        )

    def test_mf_confirm_hook_sites_disjoint_and_valid(self):
        manifests = zone.load_manifests(REPO_ROOT)
        hooks = manifests['mf-confirm']['hooks']
        expected = {
            0x40E107BC: ('2a030035', 'B', 'mf_confirm_thresh_entry'),
            0x40DAC0C8: ('da0e0194', 'BL', 'mf_confirm_admit_entry'),
            0x40DAC0D0: ('d80e0194', 'BL', 'mf_confirm_admit_entry'),
            0x40DAC6A4: ('630d0194', 'BL', 'mf_confirm_admit_entry'),
        }
        actual = {int(h['va'], 16): (h['stock'], h['kind'], h['handler']) for h in hooks}
        self.assertEqual(actual, expected)
        self.assertEqual(manifests['focus-distance']['hooks'], [])

        # Confirm zero overlap in full profile with all other modules and compat adapters
        for nfp in (False, True):
            plan = build_plan(profile='full', with_nfp=nfp)
            self.assertIn('mf-confirm', plan['zone_modules'])
            self.assertIn('focus-distance', plan['zone_modules'])
            areas = areas_for_plan(plan)
            self.assertEqual(audit_areas(areas), [])

        # Confirm independent toggling works cleanly on core profile
        for subset in (['mf-confirm'], ['focus-distance'], ['mf-confirm', 'focus-distance']):
            plan = build_plan(profile='core', enable=subset)
            self.assertEqual(plan['zone_modules'], subset)
            self.assertEqual(audit_areas(areas_for_plan(plan)), [])

    def test_compiled_objects_scalar_only_no_fp_simd(self):
        clang = shutil.which('clang-21') or shutil.which('clang')
        objdump = shutil.which('llvm-objdump') or shutil.which('llvm-objdump-21')
        if not clang or not objdump:
            self.skipTest('clang / llvm-objdump unavailable')

        manifests = zone.load_manifests(REPO_ROOT)
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            for mid in ('mf-confirm', 'focus-distance'):
                mod_dir = REPO_ROOT / 'modules' / mid
                incs = ['-I', str(REPO_ROOT / 'core/include'), '-I', str(REPO_ROOT / 'core/display/include')]
                for inc in manifests[mid]['include']:
                    incs += ['-I', str(mod_dir / inc)]
                for unit in manifests[mid]['units']:
                    src = mod_dir / unit
                    out_obj = td_path / f'{mid}_{src.stem}.o'
                    if src.suffix == '.S':
                        cmd = [clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(src), '-o', str(out_obj)]
                    else:
                        cmd = [clang, *zone.CFLAGS, *incs, '-c', str(src), '-o', str(out_obj)]
                    r = subprocess.run(cmd, capture_output=True, text=True)
                    self.assertEqual(r.returncode, 0, msg=f'{src}: {r.stderr}')
                    d = subprocess.run([objdump, '-d', str(out_obj)], capture_output=True, text=True, check=True)
                    for line in d.stdout.splitlines():
                        if '\t' not in line:
                            continue
                        parts = line.split('\t')
                        if len(parts) < 3:
                            continue
                        insn = ' '.join(parts[2:])
                        self.assertIsNone(FP_SIMD_RE.search(insn), msg=f'FP/SIMD in {src}: {line}')


if __name__ == '__main__':
    unittest.main()
