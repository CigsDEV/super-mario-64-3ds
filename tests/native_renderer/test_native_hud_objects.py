"""BUILD165 gate: the top screen's in-game HUD as GPU quads equals the CPU bridge planes (no Azahar)."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from prepare_integrated_native_renderer import (native_affine_ppu_patch,affine_memo_patch,ppu_cost_cuts_patch,ppu_bug_fixes_patch,
    gpu_alpha_patch,gpu_layers_patch,native_background_compose,candidate_change_patch,native_map_tone_patch,native_map_objects_patch)


class NativeHudObjectsTests(unittest.TestCase):
    def test_hud_quads_equal_cpu_bridge_planes(self):
        port=ROOT/'third_party/sm64ds-3ds/port'
        # The game build's PPU chain (prepare_integrated_native_renderer.py
        # patch order), without its platform-only patches.
        source,header=native_affine_ppu_patch((port/'ntr/ppu.cpp').read_text(),(port/'ntr/include/ntr/ppu.h').read_text())
        source=ppu_bug_fixes_patch(ppu_cost_cuts_patch(affine_memo_patch(source)))
        for patch in (gpu_alpha_patch,gpu_layers_patch,native_background_compose,candidate_change_patch,native_map_tone_patch,native_map_objects_patch):
            source,header=patch(source,header)
        with tempfile.TemporaryDirectory(prefix='native-hud-objects-') as temporary:
            folder=Path(temporary);(folder/'ntr').mkdir();(folder/'ntr/ppu.h').write_text(header)
            (folder/'ppu.cpp').write_text(source)
            staged=folder/'platform/3ds/native_renderer';staged.mkdir(parents=True)
            for name in ('ds2d_tone.hpp','ds2d_objects.hpp','ds2d_textures.hpp','ds2d_hud.hpp','affine_image.hpp','contracts.hpp'):
                shutil.copyfile(ROOT/'source/native_renderer'/name,staged/name)
            program=folder/'native_hud_objects_reference'
            command=[shutil.which('clang++') or shutil.which('c++'),'-std=c++17','-O2','-g','-D__3DS__',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer',
                '-I'+str(folder),'-I'+str(port/'ntr/include'),'-I'+str(ROOT/'source/native_renderer'),
                '-I'+str(ROOT/'source/integrated_native/renderer'),
                str(ROOT/'tests/native_renderer/native_hud_objects_reference.cpp'),str(folder/'ppu.cpp'),
                str(port/'ntr/vram_banks.cpp'),str(port/'ntr/bitmap.cpp'),'-o',str(program)]
            built=subprocess.run(command,text=True,capture_output=True)
            self.assertEqual(built.returncode,0,built.stdout+built.stderr)
            result=subprocess.run([str(program)],text=True,capture_output=True)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('PASS: 215 states (198 admitted, 17 refused)',result.stdout)
            print(result.stdout.strip())


if __name__=='__main__':unittest.main()
