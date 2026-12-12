"""Detached EXTERNAL research gate. Never certifies a native Blender build."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile
import time

# Historical EXTERNAL18 is not a gate: EXTERNAL19 supersedes its weak oracle.
PROBES = {
    '04': ('external04_codec_probe.py', r'^\d+ (?:smooth_coords|sparse_delta|noisy_delta|all_bits) \d+ \d+ \d+ \d+ best_ratio ', 8),
    '11': ('external11_filter_locality_probe.cpp', r'^126 exact reference and roundtrip cases$', 1),
    '12': ('external12_avx2_filter_probe.cpp', r'^112 exact decode cases$', 1),
    '13': ('external13_grid_memory_probe.py', r'^Exact index sequence cases: 234$', 1),
    '15': ('external15_ccg_seam_probe.py', r'^ordered raw replay exact: 1536/1536$', 1),
    '16': ('external16_pbvh_order_probe.cpp', r'^1750 exact ordering/query model cases; 695 incomplete admissions correctly rejected$', 1),
    '17': ('external17_brush_admission_probe.py', r'^1000 exact staged vs dense sequences; 2000 rejected transactions; 736 merged-pass mismatches; all master inputs unchanged$', 1),
    '19': ('external19_page_contract_probe.py', r'^3000/3000 multichannel publication rounds PASS;', 1),
}
FLAGS = ['-O3', '-std=c++17', '-fno-fast-math']

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def run(cmd, timeout):
    start = time.monotonic()
    env = dict(os.environ)
    env.pop('PYTHONOPTIMIZE', None)
    env['LC_ALL'] = 'C'
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, errors='replace', timeout=timeout, env=env)
        return {'cmd': cmd, 'rc': p.returncode, 'stdout': p.stdout, 'stderr': p.stderr, 'seconds': time.monotonic()-start}
    except (OSError, subprocess.TimeoutExpired) as e:
        return {'cmd': cmd, 'rc': None, 'error': str(e), 'seconds': time.monotonic()-start}

def classify(key, result):
    if result['rc'] != 0:
        return 'FAIL'
    s = result.get('stdout', '')
    if key == '12' and s.strip() == 'AVX2 unavailable; skip':
        return 'SKIP'
    _, pattern, count = PROBES[key]
    if len(re.findall(pattern, s, re.M)) != count:
        return 'FAIL'
    # Additional witnesses for tests with multiple conclusions.
    if key == '15' and 'mixed raw/published differs from full raw mean: 1536/1536' not in s:
        return 'FAIL'
    if key == '16' and len(re.findall(r'^n=\d+ kind=\w+ legacy=[\d.]+ ms sort=[\d.]+ ms$', s, re.M)) != 9:
        return 'FAIL'
    if key == '11' and len(re.findall(r'^tile=\d+ encode [\d.]+ decode [\d.]+ ms$', s, re.M)) != 8:
        return 'FAIL'
    if key == '12' and len(re.findall(r'^n=\d+ width=\d+ ref=[\d.]+ blocked=[\d.]+ avx2=[\d.]+ ms$', s, re.M)) != 6:
        return 'FAIL'
    return 'PASS'

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=Path(__file__).resolve().parent)
    p.add_argument('--report', type=Path, required=True)
    p.add_argument('--only', nargs='+', choices=PROBES, default=list(PROBES))
    p.add_argument('--cxx', default='g++')
    p.add_argument('--timeout', type=int, default=120)
    a = p.parse_args()
    if a.timeout <= 0 or len(set(a.only)) != len(a.only):
        p.error('positive timeout and distinct probe IDs required')
    if a.report.exists():
        p.error('report already exists; choose a fresh path')
    report = {'schema': 1, 'scope': 'detached research only', 'native_qualified': False,
              'python': sys.version, 'platform': platform.platform(), 'machine': platform.machine(),
              'compiler': run([a.cxx, '--version'], 10), 'runner_sha256': sha(Path(__file__)),
              'requested': a.only, 'unrequested': [k for k in PROBES if k not in a.only], 'results': []}
    with tempfile.TemporaryDirectory(prefix='external20-') as tmp:
        for k in a.only:
            name = PROBES[k][0]
            source = (a.root / name).resolve()
            row = {'id': k, 'file': name, 'status': 'MISSING'}
            report['results'].append(row)
            if not source.is_file():
                continue
            row['sha256'] = sha(source)
            if source.suffix == '.cpp':
                binary = Path(tmp) / ('probe'+k+('.exe' if os.name == 'nt' else ''))
                row['build'] = run([a.cxx, *FLAGS, str(source), '-o', str(binary)], a.timeout)
                if row['build']['rc'] != 0 or not binary.is_file():
                    row['status'] = 'FAIL'
                    continue
                row['binary_sha256'] = sha(binary)
                cmd = [str(binary)]
            else:
                cmd = [sys.executable, '-I', '-B', str(source)]
            row['run'] = run(cmd, a.timeout)
            row['status'] = classify(k, row['run'])
            if sha(source) != row['sha256']:
                row['status'] = 'FAIL'
                row['error'] = 'source changed during run'
    ok = all(r['status'] == 'PASS' for r in report['results'])
    report['status'] = 'PASS_FULL' if ok and not report['unrequested'] else 'PASS_SUBSET' if ok else 'INCOMPLETE_OR_FAILED'
    # Exclusive creation prevents overwriting earlier evidence.
    a.report.parent.mkdir(parents=True, exist_ok=True)
    with a.report.open('x', encoding='utf-8') as f:
        json.dump(report, f, indent=2)
    print(report['status'], ', '.join(r['id']+':'+r['status'] for r in report['results']))
    return 0 if ok else 1

if __name__ == '__main__':
    sys.exit(main())
