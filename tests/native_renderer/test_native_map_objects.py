"""BUILD164 gate: the bottom map's sprites as GPU quads, brightness per plane (no Azahar)."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from prepare_integrated_native_renderer import (native_affine_ppu_patch,affine_memo_patch,ppu_cost_cuts_patch,
    gpu_alpha_patch,gpu_layers_patch,native_map_tone_patch,native_map_objects_patch)


class NativeMapObjectsTests(unittest.TestCase):
    def build(self,folder,program,*defines):
        port=ROOT/'third_party/sm64ds-3ds/port'
        command=[shutil.which('clang++') or shutil.which('c++'),'-std=c++17','-O2','-g','-D__3DS__',*defines,
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer',
            '-I'+str(folder),'-I'+str(port/'ntr/include'),'-I'+str(ROOT/'source/native_renderer'),
            str(ROOT/'tests/native_renderer'/program),str(folder/'ppu.cpp'),
            str(port/'ntr/vram_banks.cpp'),str(port/'ntr/bitmap.cpp'),'-o',str(folder/program.removesuffix('.cpp'))]
        built=subprocess.run(command,text=True,capture_output=True)
        self.assertEqual(built.returncode,0,built.stdout+built.stderr)
        result=subprocess.run([str(folder/program.removesuffix('.cpp'))],text=True,capture_output=True)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        return result.stdout

    def test_quads_equal_planes_and_cpu_ppu(self):
        port=ROOT/'third_party/sm64ds-3ds/port'
        source,header=native_affine_ppu_patch((port/'ntr/ppu.cpp').read_text(),(port/'ntr/include/ntr/ppu.h').read_text())
        source=ppu_cost_cuts_patch(affine_memo_patch(source))
        source,header=gpu_alpha_patch(source,header)
        source,header=gpu_layers_patch(source,header)
        with self.assertRaises(ValueError):native_map_objects_patch(source,header)  # needs the tone patch
        source,header=native_map_tone_patch(source,header)
        source,header=native_map_objects_patch(source,header)
        with self.assertRaises(ValueError):native_map_objects_patch(source,header)
        with tempfile.TemporaryDirectory(prefix='native-map-objects-') as temporary:
            folder=Path(temporary);(folder/'ntr').mkdir();(folder/'ntr/ppu.h').write_text(header)
            (folder/'ppu.cpp').write_text(source)
            staged=folder/'platform/3ds/native_renderer';staged.mkdir(parents=True)
            for name in ('ds2d_tone.hpp','ds2d_objects.hpp','ds2d_textures.hpp','affine_image.hpp','contracts.hpp'):
                shutil.copyfile(ROOT/'source/native_renderer'/name,staged/name)
            # Without the hook every earlier publication is unchanged.
            out=self.build(folder,'affine_front_reference.cpp','-DSM64DS_NATIVE_MAP_TONE')
            self.assertIn('7962624 pixels checked',out)
            out=self.build(folder,'native_map_tone_reference.cpp')
            self.assertIn('PASS: 51 tone publications',out)
            out=self.build(folder,'native_map_objects_reference.cpp')
            self.assertIn('PASS: 84 publications (59 as quads, 25 refused, 12 with GPU text layers, 11 semi-transparent), 8 pause dims',out)
            print(out.strip())


if __name__=='__main__':unittest.main()
