"""Optional process-tree telemetry. Missing sensors are null, never zero."""
import time, subprocess, shutil
try:
    import psutil
except ImportError:
    psutil=None

def sample(pid):
    row={"monotonic_s":time.monotonic(),"rss_bytes":None,"gpu_process_mib":None,"gpu_device_mib":None}
    if psutil:
        try:
            root=psutil.Process(pid)
            processes=[root]+root.children(recursive=True)
            row["rss_bytes"]=sum(p.memory_info().rss for p in processes)
        except (psutil.Error,OSError):
            pass
    if shutil.which("nvidia-smi"):
        try:
            p=subprocess.run(["nvidia-smi","--query-gpu=memory.used","--format=csv,noheader,nounits"],capture_output=True,text=True,timeout=3,check=True)
            row["gpu_device_mib"]=[int(x.strip()) for x in p.stdout.splitlines() if x.strip()]
        except (OSError,ValueError,subprocess.SubprocessError):
            pass
    return row

def wait_sampled(proc,timeout,output,interval=2):
    import json
    start=time.monotonic()
    with open(output,"x",encoding="utf-8") as f:
        while proc.poll() is None:
            if time.monotonic()-start>=timeout:
                raise subprocess.TimeoutExpired(proc.args,timeout)
            f.write(json.dumps(sample(proc.pid))+"\n")
            f.flush()
            try: return proc.wait(timeout=min(interval,max(.01,timeout-(time.monotonic()-start))))
            except subprocess.TimeoutExpired: pass
    return proc.returncode

def summarize(path):
    import json
    from pathlib import Path
    rows=[json.loads(line) for line in Path(path).read_text(encoding="utf-8").splitlines() if line.strip()]
    rss=[r["rss_bytes"] for r in rows if r.get("rss_bytes") is not None]
    gpu=[r["gpu_device_mib"] for r in rows if r.get("gpu_device_mib")]
    widths={len(v) for v in gpu}
    return {"samples":len(rows),"rss_samples":len(rss),"rss_peak_bytes":max(rss,default=None),
            "gpu_samples":len(gpu),"gpu_device_peak_mib":[max(v[i] for v in gpu) for i in range(len(gpu[0]))] if gpu and len(widths)==1 else None,
            "sample_span_s":rows[-1]["monotonic_s"]-rows[0]["monotonic_s"] if len(rows)>1 else None,
            "gpu_process_peak_mib":None,"qualification":False}
