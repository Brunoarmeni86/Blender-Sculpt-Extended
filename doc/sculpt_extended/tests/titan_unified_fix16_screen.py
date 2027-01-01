"""FIX16 geometry screening, same executable and FIX14 baseline."""
import os, pathlib, sys, json, subprocess, textwrap, array, math, shutil
old=pathlib.Path(sys.argv[1]); root=pathlib.Path(sys.argv[2]); exe=sys.argv[3]
code=(old/"fusion05.py").read_text(encoding="utf-8-sig")
start=code.index("    env=os.environ.copy()")
end=code.index("    if on==14 and diagnostic_env is None:",start)
setup=textwrap.dedent(code[start:end])
a=code.index("def compare(x,y):"); b=code.index("# Separate verification process",a)
exec(code[a:b])
base=(old/"full_bse_bake_multipass_ab.py").read_text(encoding="utf-8-sig")
anchor=next(line for line in base.splitlines() if line.startswith("    uv_values =") or line.startswith("    uv_values="))
patch='''    case=os.environ["BSE_FIX15_CASE"]
    uv_values=[]
    for fi,face in enumerate(faces):
        for idx in face:
            u=(idx%(n+1))/n
            v=(idx//(n+1))/n
            if case=="seam":
                u=(u*.8 if fi%n<n//2 else .2+u*.8)
            elif case=="mirror" and fi%n>=n//2:
                u=1-u
            elif case=="overlap":
                u=u*2 if fi%n<n//2 else (u-.5)*2
            uv_values.extend((.05+.9*u,.05+.9*v))'''
flags=["UV_OWNER_REJECT","UV_CENTER_REUSE","SCALAR_TRIANGLE_UV","SCALAR_UV_AXES","SCALAR_CENTER_ONLY","NORMAL_SAMPLE_REUSE","GRID_CELL","SHARED_GRID_CELL"]
variants=[("A1",14)]+[("F"+str(i),14) for i in range(len(flags))]+[("X1",14),("A2",14)]
records=[]; rows=[]
for case in ("seam","overlap","mixed"):
    folder=root/case; folder.mkdir()
    src=base.replace(anchor,patch)
    if case=="mixed":
        needle="    mesh.from_pydata(vertices,[],faces)"
        assert src.count(needle)==1
        src=src.replace(needle,"    faces=[part for i,f in enumerate(faces) for part in ((f[:3],(f[0],f[2],f[3])) if i%3==0 else (f,))]\n"+needle)
    if case=="multilayer":
        needle="        start=time.perf_counter()"
        assert src.count(needle)==1
        src=src.replace(needle,'        if len(bpy.context.object.data.uv_layers)<2:\n            mesh=bpy.context.object.data\n            layer=mesh.uv_layers.new(name="FIX15_Secondary",do_init=True)\n            for loop in layer.data: loop.uv.x=1-loop.uv.x\n            mesh.uv_layers.active_index=0\n            bpy.context.view_layer.update()\n'+needle)
    source=folder/"fixture.py"; compile(src,str(source),"exec"); source.write_text(src,encoding="utf-8")
    shutil.copy2(old/"full_bse_bake_single_ab.py",folder)
    for label,on in variants:
        if shutil.disk_usage(root).free < 10*1024**3: raise RuntimeError("Disk guard")
        profile="FIX14"; grid=32; mode="direct"; check=True
        exec(setup)
        env.update(BSE_GRID="32",BSE_CHECK="1",BSE_MULTI_ROUTE="batch",BSE_FIX14_RECOVERY="0",BSE_FIX15_CASE=case)
        env["BLENDER_MULTIRES_BAKE_UV_OWNER_FIX14"]="1"
        for flag in ("UV_OWNER_REJECT","UV_CENTER_REUSE","SCALAR_TRIANGLE_UV","SCALAR_UV_AXES","SCALAR_CENTER_ONLY","NORMAL_SAMPLE_REUSE","GRID_CELL","SHARED_GRID_CELL"):
            env["BLENDER_MULTIRES_BAKE_"+flag+"_FIX16"]=str(int(label.startswith("X") or (label.startswith("F") and flag==flags[int(label[1:])])) )
        report=folder/(label+".json")
        args=[exe,"--background","--factory-startup","--python-exit-code","1"]
        if case=="threads": args+=["--threads","2" if label.endswith("1") else "6"]
        args+=["--python",str(source),"--","--native","--output",str(report),"--size","512"]
        try:
            with report.with_suffix(".log").open("w") as log:
                subprocess.run(args,env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=180)
            data=json.loads(report.read_text())
            assert len(data["results"])==3
            trace=report.with_suffix(".log").read_text(encoding="utf-8",errors="replace")
            activation=trace.count("[FUSION05_GROUP] route=fused")+trace.count("[FUSION04_PAIR] route=fused")
            records.append(dict(case=case,label=label,activation=activation,**data))
        except Exception as e:
            records.append(dict(case=case,label=label,error=str(e)))
        (root/"sessions.json").write_text(json.dumps(records,indent=2))
    for label,ref in [(label,"A1") for label,on in variants if label!="A1"]:
        for level in range(3):
            for name in ("Normal","Tangent","Vector","Scalar"):
                row=dict(case=case,label=label,reference=ref,level=level,map=name)
                try:
                    row.update(compare(folder/f"{ref}_{level}_{name}.bin",folder/f"{label}_{level}_{name}.bin"))
                    limit={"Normal":2e-6,"Tangent":2e-6,"Vector":2e-5,"Scalar":1e-2}[name]
                    rms={"Normal":2e-7,"Tangent":2e-7,"Vector":2e-6,"Scalar":2e-4}[name]
                    row["pass"]=row["coverage_mismatch"]==0 and row["max_abs"]<=limit and row["rms"]<=rms
                except Exception as e: row.update(error=str(e),**{"pass":False})
                rows.append(row)
    (root/"numeric.json").write_text(json.dumps(rows,indent=2))
assert len(records)==33 and all("error" not in r and r["activation"]>0 for r in records)
assert len(rows)==360 and all(r["pass"] for r in rows)
print("FIX16_D1C_NUMERIC_PASS")
