# SPDX-License-Identifier: GPL-2.0-or-later
"""One disposable GUI Undo lane; launch in real Blender, not --background."""
import argparse
from collections import Counter
import json
from pathlib import Path
import sys
import traceback

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run_full_bse_sym01_native import axis_fixture, cycle, oracle, digest, require
from full_bse_sym01_mask_native import read_mesh_state, expected_positions, script_provenance
import bpy


SPECS = (('history_point', 'FLOAT', 'POINT'), ('history_edge', 'FLOAT', 'EDGE'),
         ('history_face', 'INT', 'FACE'), ('.sculpt_mask', 'FLOAT', 'POINT'),
         ('.sculpt_face_set', 'INT', 'FACE'))


def capture_mesh(m):
    co = tuple(tuple(v.co) for v in m.vertices)
    require(len(set(co)) == len(co), 'duplicate coordinate keys')
    edge_indices = tuple(tuple(e.vertices) for e in m.edges)
    face_indices = tuple(tuple(f.vertices) for f in m.polygons)
    edges = tuple(tuple(sorted(co[i] for i in e)) for e in edge_indices)
    faces = tuple(cycle([co[i] for i in f]) for f in face_indices)
    domains = {'POINT': co, 'EDGE': edges, 'FACE': faces}
    raw_channels, channels = {}, {}
    for name, kind, domain in SPECS:
        attr = m.attributes.get(name)
        require(attr is not None and attr.data_type == kind and attr.domain == domain,
                'channel identity: ' + name)
        keys = domains[domain]
        require(len(attr.data) == len(keys), 'channel cardinality: ' + name)
        values = tuple(item.value for item in attr.data)
        raw_channels[name] = values
        channels[name] = tuple(sorted(zip(keys, values)))
    uv = m.uv_layers.get('history_uv')
    color = m.color_attributes.get('history_color')
    require(uv is not None and color is not None and len(uv.data) == len(m.loops)
            and len(color.data) == len(co), 'UV/color cardinality')
    raw_channels['uv'] = tuple(tuple(x.uv) for x in uv.data)
    raw_channels['color'] = tuple(tuple(x.color) for x in color.data)
    channels['uv'] = tuple(sorted(cycle([(co[m.loops[i].vertex_index], tuple(uv.data[i].uv))
                                           for i in f.loop_indices]) for f in m.polygons))
    channels['color'] = tuple(sorted(zip(co, raw_channels['color'])))
    for name, values, keys in [('vertex_hidden', m.vertices, co), ('edge_hidden', m.edges, edges),
                               ('face_hidden', m.polygons, faces)]:
        raw_channels[name] = tuple(bool(x.hide) for x in values)
        channels[name] = tuple(sorted(zip(keys, raw_channels[name])))
    return {'coords': tuple(sorted(co)), 'edges': tuple(sorted(edges)), 'faces': tuple(sorted(faces)),
            'channels': channels, 'raw': (co, edge_indices, face_indices, raw_channels)}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--mode', choices=['EDIT', 'SCULPT'], required=True)
    p.add_argument('--route', choices=['standard', 'shape', 'topology'], default='standard')
    p.add_argument('--direction', choices=[s+'_'+a for a in 'XYZ' for s in ('NEGATIVE', 'POSITIVE')], default='NEGATIVE_X')
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--baseline-push', action='store_true')
    p.add_argument('--suppress-undo', action='store_true', help='negative control: use the default bpy.ops suppression on forward only')
    p.add_argument('--expected-binary', required=True)
    p.add_argument('--quit-after-report', action='store_true',
                   help='close only this disposable GUI process after writing evidence')
    args = p.parse_args(sys.argv[sys.argv.index('--')+1:])
    require(not bpy.app.background and '--factory-startup' in sys.argv and not bpy.data.filepath,
            'requires a fresh disposable GUI process')
    require(not args.out.exists(), 'output already exists')
    binary = Path(bpy.app.binary_path)
    require(digest(binary) == args.expected_binary.lower(), 'binary hash mismatch')
    axis = 'XYZ'.index(args.direction[-1]); sign = -1 if args.direction.startswith('NEGATIVE') else 1
    pts, polys = axis_fixture(axis)
    name = 'SYM01_GUI_DIAGNOSTIC'
    report = {'schema': 'bse.symfinal01-native02-gui/1', 'result': 'INCOMPLETE', 'binary_sha256': args.expected_binary.lower(),
              'build_hash': bpy.app.build_hash.decode(), 'script_sha256': digest(__file__), 'mode': args.mode,
              'route': args.route, 'direction': args.direction, 'baseline_push': args.baseline_push,
              'forward_python_undo_enabled': not args.suppress_undo,
              'event_source': 'GUI timer with real VIEW_3D context; not physical keyboard events', 'states': {}, 'checks': {}}
    stages = iter(['setup', 'mode', 'select', 'baseline', 'push', 'read_push', 'forward', 'after',
                   'undo1', 'read_undo1', 'redo1', 'read_redo1', 'undo2', 'read_undo2', 'redo2', 'read_redo2', 'finish'])

    def context():
        for w in bpy.context.window_manager.windows:
            for a in w.screen.areas:
                if a.type == 'VIEW_3D':
                    for r in a.regions:
                        if r.type == 'WINDOW':
                            return bpy.context.temp_override(window=w, area=a, region=r)
        raise RuntimeError('real VIEW_3D context missing')

    def record(label):
        bpy.context.view_layer.update()
        obj = bpy.context.active_object
        row = {'owner': obj.name if obj else None, 'mode': obj.mode if obj else None,
               'context_mode': bpy.context.mode}
        report['states'][label] = row
        require(obj is not None and obj.name == name and obj.type == 'MESH', 'active owner mismatch')
        row['mesh'] = read_mesh_state(obj, capture_mesh)
        report['checks'][label+'_mode'] = (obj.mode == args.mode and
            bpy.context.mode == ('EDIT_MESH' if args.mode == 'EDIT' else 'SCULPT'))
        return row['mesh']

    def same(a, b):
        return all(a[k] == b[k] for k in ('coords', 'edges', 'faces', 'channels'))

    def finish():
        report['checks']['all_history_states'] = set(report['states']) >= {'before', 'after', 'undo1', 'redo1', 'undo2', 'redo2'}
        report['binary_unchanged'] = digest(binary) == args.expected_binary.lower()
        report['result'] = 'PASS' if report['binary_unchanged'] and report['checks'] and all(report['checks'].values()) else 'FAIL'
        with args.out.open('x', encoding='utf-8') as f:
            json.dump(report, f, indent=2, allow_nan=False)
        print('SYM01_GUI_RESULT', report['result'], str(args.out), flush=True)
        if args.quit_after_report:
            def quit_disposable():
                bpy.ops.wm.quit_blender('EXEC_DEFAULT')
                return None
            bpy.app.timers.register(quit_disposable, first_interval=.2)

    def tick():
        stage = next(stages, 'finish')
        print('SYM01_GUI_STAGE', stage, flush=True)
        try:
            with context():
                if stage == 'setup':
                    bpy.context.preferences.edit.use_global_undo = True
                    bpy.context.preferences.edit.undo_steps = 32
                    bpy.context.preferences.edit.undo_memory_limit = 0
                    for obj in list(bpy.data.objects):
                        bpy.data.objects.remove(obj, do_unlink=True)
                    mesh = bpy.data.meshes.new(name)
                    mesh.from_pydata(pts, [], polys); mesh.update()
                    obj = bpy.data.objects.new(name, mesh)
                    bpy.context.scene.collection.objects.link(obj)
                    bpy.context.view_layer.objects.active = obj; obj.select_set(True)
                    for n, k, d in SPECS: mesh.attributes.new(n, k, d)
                    mesh.uv_layers.new(name='history_uv')
                    mesh.color_attributes.new(name='history_color', type='FLOAT_COLOR', domain='POINT')
                    for n, k, _ in SPECS:
                        for i, item in enumerate(mesh.attributes[n].data):
                            item.value = (.5 if pts[i][axis]*sign < 0 else 0.) if n == '.sculpt_mask' else (i+1 if k == 'INT' else (i+1)/64.)
                    for i, item in enumerate(mesh.uv_layers['history_uv'].data): item.uv = ((i+1)/64., .25)
                    for i, item in enumerate(mesh.color_attributes['history_color'].data): item.color = ((i+1)/32., .25, .75, 1.)
                    if args.route != 'standard':
                        report['installed_scripts'] = script_provenance()
                        obj.sculpt_symref_preview.edit_direction = ('-' if sign < 0 else '') + args.direction[-1]
                        obj.sculpt_symref_preview.edit_selected_only = False
                elif stage == 'mode':
                    require(bpy.ops.object.mode_set('EXEC_DEFAULT', True, mode=args.mode) == {'FINISHED'}, 'mode entry')
                elif stage == 'select':
                    if args.mode == 'EDIT': require(bpy.ops.mesh.select_all('EXEC_DEFAULT', True, action='SELECT') == {'FINISHED'}, 'select')
                elif stage == 'baseline':
                    record('before')
                elif stage == 'push':
                    if args.baseline_push:
                        require(bpy.ops.ed.undo_push('EXEC_DEFAULT', True, message='SYM01 GUI baseline') == {'FINISHED'}, 'baseline push')
                elif stage == 'read_push':
                    if args.baseline_push:
                        report['checks']['baseline_push_exact'] = same(record('after_push'), report['states']['before']['mesh'])
                elif stage == 'forward':
                    if args.route == 'standard':
                        if args.mode == 'EDIT': result = bpy.ops.mesh.symmetrize('EXEC_DEFAULT', not args.suppress_undo, direction=args.direction, threshold=.0001)
                        else:
                            bpy.context.scene.tool_settings.sculpt.symmetrize_direction = args.direction
                            result = bpy.ops.sculpt.symmetrize('EXEC_DEFAULT', not args.suppress_undo, merge_tolerance=.0001)
                    elif args.route == 'shape': result = bpy.ops.mesh.symmetrize_reference_shape_preview('EXEC_DEFAULT', not args.suppress_undo, space='LOCAL', method='TOPOLOGY', distance=.1)
                    else: result = bpy.ops.mesh.symmetrize_reference_preview('EXEC_DEFAULT', not args.suppress_undo, space='LOCAL', respect_mask=True)
                    require(result == {'FINISHED'}, 'forward operator')
                elif stage == 'after':
                    before = report['states']['before']['mesh']; after = record('after')
                    report['checks']['forward_nonvacuous'] = not same(before, after)
                    if args.route == 'standard':
                        want_p, want_f = oracle(pts, polys, axis, sign)
                        report['checks']['forward_geometry'] = Counter(after['coords']) == want_p and Counter(after['faces']) == want_f
                    else:
                        report['checks']['forward_geometry'] = after['raw'][0] == expected_positions(before['raw'][0], .5, axis=axis, sign=sign)
                        report['checks']['forward_channels'] = after['raw'][1:] == before['raw'][1:]
                elif stage.startswith(('undo', 'redo')):
                    op = bpy.ops.ed.undo if stage.startswith('undo') else bpy.ops.ed.redo
                    require(op.poll() and op('EXEC_DEFAULT', True) == {'FINISHED'}, stage+' result')
                elif stage.startswith('read_'):
                    label = stage[5:]
                    actual = record(label)
                    expected = report['states']['before' if label.startswith('undo') else 'after']['mesh']
                    report['checks'][label+'_exact'] = same(actual, expected)
                elif stage == 'finish':
                    finish(); return None
            return .2
        except Exception:
            report['error'] = traceback.format_exc()
            report['checks']['completed'] = False
            finish(); return None

    bpy.app.timers.register(tick, first_interval=.2)


if __name__ == '__main__':
    main()
