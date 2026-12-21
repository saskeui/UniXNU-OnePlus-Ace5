"""Apply all eight GPU/audio/Wi-Fi selections using the production composer."""
from pathlib import Path
from itertools import product
import tempfile
from driver_module_fixture import apply_modules

for flags in product((False, True), repeat=3):
    selected = [name for name, enabled in zip(('wifi', 'gpu', 'audio'), flags) if enabled]
    with tempfile.TemporaryDirectory() as directory:
        folder = Path(directory)
        apply_modules(folder, selected)
        units = (folder / 'iokit/conf/files.arm64').read_text()
        for name, unit in (('wifi', 'GiuliaWiFi.cpp'), ('gpu', 'GiuliaGPU.cpp'), ('audio', 'GiuliaAudio.cpp')):
            assert units.count(unit) == int(name in selected)
        assert units.count('GiuliaPlatformResources.cpp') == bool(selected)
        if 'gpu' in selected:
            arm = folder / 'iokit/Kernel/arm'
            assert 'giulia_sha256.h' in (arm / 'giulia_gpu_pack.h').read_text()
            assert 'giulia_platform_power_report.h' in (arm / 'giulia_platform_power.h').read_text()
            gpu_cpp = (arm / 'GiuliaGPU.cpp').read_text()
            for header in ('giulia_gpu_cmd_db.h', 'giulia_gpu_a750_legacy_hfi.h', 'giulia_gpu_g3_probe.h', 'giulia_gpu_a750_start.h', 'giulia_gpu_a750_ring.h', 'giulia_gpu_a750_live.h', 'giulia_gpu_a750_blit.h', 'giulia_gpu_a750_compute.h', 'giulia_gpu_a750_draw3d.h', 'giulia_gpu_a750_tex.h', 'giulia_gpu_uabi.h', 'giulia_gpu_submit.h', 'giulia_gpu_userclient.h', 'giulia_gpu_userclient_impl.h'):
                assert (arm / header).is_file(), header
                assert f'#include "{header}"' in gpu_cpp, header
                body = (arm / header).read_text()
                assert '#include <stdint.h>' not in body and '#include <stddef.h>' not in body, header
            assert 'static_assert(sizeof(GiuliaGPU) <= 16384u' in gpu_cpp
            for source in (Path(__file__).resolve().parents[1] / 'ios16/gpu').iterdir():
                if not source.is_file():
                    continue
                expected = 'giulia_gpu_fence_native.cpp' if source.name == 'giulia_gpu_fence_native.c' else source.name
                assert (arm / expected).is_file(), expected
print('All eight GPU/audio/Wi-Fi profiles apply with unique shared platform registration')
