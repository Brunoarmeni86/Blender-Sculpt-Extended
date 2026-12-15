"""NATIVE02 read-only replay audit. Not a native qualification runner."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import unittest


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def cycle(face):
    return min(tuple(face[i:] + face[:i]) for i in range(len(face)))


def canonical(data):
    if data.get('schema') != 'bse.sym01-bmesh/1':
        raise ValueError('snapshot schema')
    vs, es, fs = (data[k] for k in ('vertices', 'edges', 'faces'))
    if not all(len(v) == 5 for v in vs) or not all(len(e) == 3 for e in es) or not all(len(f) == 4 for f in fs):
        raise ValueError('snapshot row width')
    co = [tuple(v[:3]) for v in vs]
    if len(set(co)) != len(co):
        raise ValueError('ambiguous coordinate key')
    def point(i):
        if type(i) is not int or not 0 <= i < len(co):
            raise ValueError('invalid vertex index')
        return co[i]
    edges = [tuple(sorted(point(i) for i in e[:2])) for e in es]
    faces = [cycle([point(i) for i in f[:3]]) for f in fs]
    if len(set(edges)) != len(edges) or len(set(faces)) != len(faces):
        raise ValueError('ambiguous topology key')
    return {'coordinates': Counter(co), 'edges': Counter(edges), 'oriented_faces': Counter(faces),
            'mask': Counter((p, v[3]) for p, v in zip(co, vs)),
            'vertex_hidden': Counter((p, v[4]) for p, v in zip(co, vs)),
            'edge_hidden': Counter((p, e[2]) for p, e in zip(edges, es)),
            'face_hidden': Counter((p, f[3]) for p, f in zip(faces, fs))}


def diff(expected, actual):
    a, b = canonical(expected), canonical(actual)
    rows = {}
    for key in a:
        missing, extra = a[key] - b[key], b[key] - a[key]
        if missing or extra:
            rows[key] = {'missing_count': sum(missing.values()), 'extra_count': sum(extra.values()),
                         'first_missing': min(missing) if missing else None,
                         'first_extra': min(extra) if extra else None}
    return {'equal': not rows, 'first_component': next(iter(rows), None), 'components': rows}


def snapshot_case(folder):
    # The NATIVE01 host assigns a distinct TEMP/TMP to each case.
    roots = sorted(folder.rglob('sym01-bmesh-*'))
    if len(roots) != 1 or not roots[0].is_dir():
        return {'status': 'UNRESOLVED', 'reason': 'expected one case-local snapshot directory', 'found': len(roots)}
    paths = sorted(roots[0].glob('bm_*.json'))
    result = {'status': 'OBSERVED_SNAPSHOT_COMPARISON', 'files': [str(p) for p in paths],
              'sha256': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}, 'comparisons': {}}
    # NATIVE01 calls live() before forward, after forward, after Undo/Redo.
    for base, observed, name in [(1, 3, 'undo1'), (2, 4, 'redo1'), (1, 5, 'undo2'), (2, 6, 'redo2')]:
        a, b = (roots[0] / ('bm_%02d.json' % i) for i in (base, observed))
        if a.is_file() and b.is_file():
            result['comparisons'][name] = diff(load(a), load(b))
    if not result['comparisons']:
        result['status'] = 'UNRESOLVED'
    return result


def audit(root):
    ordinary = root / 'ordinary'
    corrected = root / 'corrected'
    report = {'schema': 'bse.symfinal01-native02-offline/1', 'native_qualification': False,
              'dyntopo': {}, 'corrected': {}, 'ordinary_failures': []}
    manifest = load(ordinary / 'results.json')
    for row in manifest['stages']:
        label = row['id']
        if row.get('result') != 'PASS':
            report['ordinary_failures'].append({'id': label, 'error': row.get('error')})
        if label.startswith('dyntopo_history_'):
            try:
                report['dyntopo'][label] = snapshot_case(ordinary / ('temp_' + label))
            except (OSError, ValueError, KeyError, TypeError) as exc:
                report['dyntopo'][label] = {'status': 'UNRESOLVED', 'reason': str(exc)}
    for phase, row in load(corrected / 'summary.json')['phases'].items():
        path = corrected / (phase + '.log')
        lines = path.read_text(encoding='utf-8', errors='replace').splitlines() if path.is_file() else []
        markers = [(i + 1, line) for i, line in enumerate(lines) if line.startswith(('[BSE_SYMMETRY_', '[AUDIT12_CCG_LIFETIME]')) or 'Correction symmetry original rehearsal refused' in line]
        report['corrected'][phase] = {'host_result': row.get('result'), 'worker_result': (row.get('native') or {}).get('result'), 'error': row.get('error'),
                                      'log_present': path.is_file(), 'markers': markers, 'cause': 'UNRESOLVED'}
    return report



def compare_replay(previous, replay):
    """Compare only repeated case identities; never merge partial runs into qualification."""
    old_o, new_o = (load(p / "ordinary" / "results.json") for p in (previous, replay))
    old_c, new_c = (load(p / "corrected" / "summary.json") for p in (previous, replay))
    binary = old_o.get("binary_sha256")
    same_binary = (isinstance(binary, str) and len(binary) == 64 and
                   all(x == binary for x in (new_o.get("binary_sha256"),
                       old_c.get("blender_sha256"), new_c.get("blender_sha256"))) and
                   all(m.get("binary_unchanged") is True for m in (old_o, new_o, old_c, new_c)))
    source = old_o.get("expected_build_hash")
    same_source = (isinstance(source, str) and len(source) == 40 and
                   all(m.get("expected_build_hash") == source for m in (new_o, old_c, new_c)))
    if not same_binary or not same_source:
        raise ValueError("replay does not share the pinned original binary/source identity")
    def ordinary(m):
        rows = m["stages"]
        result = {r["id"]: r for r in rows}
        if len(result) != len(rows):
            raise ValueError("duplicate ordinary case identity")
        return result
    groups = (("ordinary", ordinary(old_o), ordinary(new_o)),
              ("corrected", old_c["phases"], new_c["phases"]))
    rows = []
    for group, old, new in groups:
        for key, row in sorted(new.items()):
            if key not in old:
                raise ValueError("unknown replay identity: " + key)
            before = old[key].get("result")
            after = row.get("result")
            build = row.get("build_hash") if group == "ordinary" else (row.get("native") or {}).get("build_hash")
            exit_code = row.get("exit_code") if group == "ordinary" else row.get("returncode")
            valid_pass = (after == "PASS" and type(exit_code) is int and exit_code == 0 and
                          row.get("crash_files") == [] and isinstance(build, str) and
                          7 <= len(build) <= 40 and source.startswith(build))
            if after == "PASS" and not valid_pass:
                after = "UNVERIFIED_PASS"
            status = ("RECOVERED" if before == "FAIL" and valid_pass else
                      "STILL_FAIL" if before == "FAIL" and after == "FAIL" else
                      "REGRESSED" if before == "PASS" and after == "FAIL" else
                      "UNCHANGED_PASS" if before == "PASS" and valid_pass else "OTHER")
            rows.append({"group": group, "id": key, "before": before, "after": after,
                         "status": status, "error": row.get("error")})
    return {"schema": "bse.symfinal01-native02-replay-comparison/1",
            "binary_sha256": binary, "binary_source": source,
            "native_qualification": False, "scope": "REPEATED_CASES_ONLY",
            "counts": dict(Counter(r["status"] for r in rows)), "cases": rows,
            "ordinary_not_replayed": sorted(set(ordinary(old_o)) - set(ordinary(new_o))),
            "corrected_not_replayed": sorted(set(old_c["phases"]) - set(new_c["phases"]))}


class TestDiff(unittest.TestCase):
    def fixture(self):
        return {'schema': 'bse.sym01-bmesh/1', 'vertices': [[0,0,0,.25,0],[1,0,0,.5,0],[0,1,0,.75,0]],
                'edges': [[0,1,0],[1,2,0],[2,0,0]], 'faces': [[0,1,2,0]]}
    def test_permutation(self):
        a = self.fixture(); b = self.fixture()
        b['vertices'].reverse(); b['edges'] = [[2,1,0],[0,2,0],[1,0,0]]; b['faces'] = [[1,0,2,0]]
        self.assertTrue(diff(a,b)['equal'])
    def test_mask(self):
        a = self.fixture(); b = self.fixture(); b['vertices'][1][3] = 0
        self.assertEqual(list(diff(a,b)['components']), ['mask'])
    def test_hidden(self):
        a = self.fixture(); b = self.fixture(); b['edges'][0][2] = 1
        self.assertEqual(list(diff(a,b)['components']), ['edge_hidden'])
    def test_orientation(self):
        a = self.fixture(); b = self.fixture(); b['faces'] = [[0,2,1,0]]
        self.assertIn('oriented_faces', diff(a,b)['components'])
    def test_bad_index(self):
        a = self.fixture(); a['edges'][0][0] = -1
        with self.assertRaises(ValueError): canonical(a)
    def test_duplicate_coordinate(self):
        a = self.fixture(); a['vertices'][1][:3] = a['vertices'][0][:3]
        with self.assertRaises(ValueError): canonical(a)


    def test_partial_replay(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            old, new = (Path(d) / p for p in ("old", "new"))
            sha, source = "a"*64, "b"*40
            def emit(root, ordinary, corrected):
                for sub in ("ordinary", "corrected"):
                    (root / sub).mkdir(parents=True)
                shared = {"binary_unchanged": True, "expected_build_hash": source}
                (root/"ordinary/results.json").write_text(json.dumps(dict(shared, binary_sha256=sha, stages=ordinary)))
                (root/"corrected/summary.json").write_text(json.dumps(dict(shared, blender_sha256=sha, phases=corrected)))
            def lane(name, result):
                return {"id":name, "result":result, "exit_code":0, "build_hash":source[:12], "crash_files":[]}
            emit(old, [lane("a","FAIL"),lane("b","PASS")], {})
            emit(new, [lane("a","PASS")], {})
            report = compare_replay(old,new)
            self.assertEqual(report["counts"], {"RECOVERED":1})
            self.assertFalse(report["native_qualification"])
            self.assertEqual(report["ordinary_not_replayed"], ["b"])
            # A bare PASS token without native exit evidence cannot count.
            p = new/"ordinary/results.json"
            data = load(p)
            data["stages"][0]["exit_code"] = 1
            p.write_text(json.dumps(data))
            self.assertEqual(compare_replay(old,new)["counts"], {"OTHER":1})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--compare-root', type=Path, help='previous replay root; compare repeated identities only')
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test:
        unittest.main(argv=[__file__])
    if not args.root or not args.out:
        parser.error('--root and --out are required')
    # Exclusive creation: never overwrite evidence.
    report = audit(args.root)
    if args.compare_root:
        report['comparison'] = compare_replay(args.compare_root, args.root)
    with args.out.open('x', encoding='utf-8') as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
        stream.write('\n')
