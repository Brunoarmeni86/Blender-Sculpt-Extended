#!/usr/bin/env python3
"""Stage and qualify original BSE portable kernels in an isolated C++20 build."""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

DONOR = "361abc4c6c830cef81088fc4953ddbbe53566430"
TARGET = "cb2693cfa64ec17e028002694d11d864c3442bce"
HEADERS = {
    "BKE_multires_immutable_page_store.hh": "5192713e13842613c4afe6899a5c6c9e32409926",
    "BKE_multires_multichannel_recovery_stage.hh": "590adfa50f6a282d2678f835a1d46347e95ab1ff",
    "BKE_multires_categorical_recovery_image.hh": "2227e91ccde9459981d9239805288e1949aa6abf",
    "BKE_multires_xperf_journal.hh": "b324fc6e5a2ec3a7177221d6c965474590b4e63a",
    "BKE_multires_xperf_normal_tile.hh": "16a7c9f83733a32049d84210a381d306635ce3be",
    "BKE_multires_xperf_normal_band.hh": "6859a45527b4b1a269a37d0dd0dfce2b813c2a56",
    "BKE_multires_xperf_normal_provider.hh": "23cd96f57208849dc352e78a473c45a30b9e9731",
    "BKE_multires_fp32_compensated.hh": "7f7a863d455a45865b6d488d854da17f61e636ba",
}
TESTS = {
    "doc/sculpt_extended/tests/t1539_immutable_page_store_test.cc": "a9444a439185b9ebbcfa475897a68f11a7c76153",
    "tests/sculpt_extended/xperf_bounded_journal_test.cc": "dba3aa3cfbb3a3e3e05ab95e437206375b8b6b96",
    "doc/sculpt_extended/tests/perf06_xperf_normal_test.cc": "c83da96edcfcf3076ee0611d8bdca51c8751a286",
    "doc/sculpt_extended/tests/stable01_fp32_compensated_test.cc": "5435fc045995bda777f7dfc4ac7446d41b7a544c",
}
CMAKE = """cmake_minimum_required(VERSION 3.21)
project(PORT54Portable LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)
enable_testing()
function(port_test name)
  add_executable(${name} tests/${name}.cc)
  target_include_directories(${name} PRIVATE include)
  target_link_libraries(${name} PRIVATE Threads::Threads)
  if(MSVC)
    target_compile_options(${name} PRIVATE /UNDEBUG /fp:strict)
  else()
    target_compile_options(${name} PRIVATE -UNDEBUG -fno-fast-math -ffp-contract=off)
  endif()
  add_test(NAME ${name} COMMAND ${name})
endfunction()
"""

def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--donor", type=Path, required=True)
    p.add_argument("--target", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    donor, target, out = (x.resolve() for x in (a.donor, a.target, a.out))
    for repo in (donor, target):
        root = Path(git(repo, "rev-parse", "--show-toplevel").decode().strip()).resolve()
        if out == root or root in out.parents:
            p.error("Output must be outside both tracked source trees")
    if git(target, "rev-parse", "HEAD").decode().strip() != TARGET:
        p.error("Target HEAD does not match the pinned official 5.4 revision")
    if git(target, "status", "--porcelain"):
        p.error("Target must be clean")
    git(donor, "cat-file", "-e", DONOR + "^{commit}")
    cmake = git(target, "show", TARGET + ":CMakeLists.txt").decode()
    if "set(CMAKE_CXX_STANDARD 20)" not in cmake:
        p.error("Pinned target C++ standard no longer matches")
    out.mkdir(parents=True, exist_ok=False)
    (out / "include").mkdir()
    (out / "tests").mkdir()
    manifest = {}
    def stage(path, sha, dest):
        data = git(donor, "show", DONOR + ":" + path)
        blob = hashlib.sha1(("blob %d\0" % len(data)).encode() + data).hexdigest()
        if blob != sha:
            raise RuntimeError("Blob identity mismatch: " + path)
        dest.write_bytes(data)
        manifest[path] = {"blob": blob, "sha256": hashlib.sha256(data).hexdigest()}
    for name, sha in HEADERS.items():
        path = "source/blender/blenkernel/" + name
        existing = subprocess.run(["git", "-C", str(target), "cat-file", "-e",
                                   TARGET + ":" + path], stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL)
        if existing.returncode == 0:
            raise RuntimeError("Upstream path collision: " + path)
        stage(path, sha, out / "include" / name)
    names = []
    for path, sha in TESTS.items():
        name = Path(path).stem
        names.append(name)
        stage(path, sha, out / "tests" / (name + ".cc"))
    (out / "CMakeLists.txt").write_text(CMAKE + "\n".join("port_test(" + n + ")" for n in names) + "\n")
    report = {"donor": DONOR, "target": TARGET, "standard": 20, "files": manifest,
              "native_blender_integration": False, "result": "NOT_RUN"}
    try:
        for command in [
            ["cmake", "-S", str(out), "-B", str(out / "build"), "-DCMAKE_BUILD_TYPE=Release"],
            ["cmake", "--build", str(out / "build"), "--config", "Release", "--parallel", "2"],
            ["ctest", "--test-dir", str(out / "build"), "-C", "Release", "--output-on-failure", "--no-tests=error"],
        ]:
            subprocess.run(command, check=True)
        if git(target, "status", "--porcelain"):
            raise RuntimeError("Target changed during qualification")
        report["result"] = "PASS"
    except BaseException:
        report["result"] = "FAIL"
        raise
    finally:
        (out / "port54_portable_receipt.json").write_text(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
