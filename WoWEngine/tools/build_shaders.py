#!/usr/bin/env python3
"""MODERN (V034-PLAN.md 4.3, the GPU's drawing): compiles src/platform/shaders/Walk3D.hlsl with DXC into SPIR-V
(Vulkan) and DXIL (D3D12) and writes src/platform/shaders/Walk3DShaders.h, the shaders as bytes, so a build needs
no shader compiler. Run it again after changing the .hlsl.

DXC must make SPIR-V: the Windows SDK's dxc.exe can't, the release zip from
github.com/microsoft/DirectXShaderCompiler/releases (or the Vulkan SDK's) can. Give its path:

    py tools/build_shaders.py --dxc C:/path/to/dxc.exe
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, "src", "platform", "shaders", "Walk3D.hlsl")
OUT = os.path.join(ROOT, "src", "platform", "shaders", "Walk3DShaders.h")
# ([Modern] "3D effects") the effects drawn over the scene
FX = os.path.join(ROOT, "src", "platform", "shaders", "Fx3D.hlsl")

STAGES = [
    # name, profile, entry, defines
    ("Vertex", "vs_6_0", "VsMain", ["VERTEX"]),
    ("Fragment", "ps_6_0", "PsMain", ["FRAGMENT"]),
    # (the owner: the nearer object drawn over the further) the objects' pass: over the ground's depth, by their order
    ("ObjectFragment", "ps_6_0", "PsMain", ["FRAGMENT", "OBJECTS"]),
    # (step 2) the picture shown in the window: the canvas over the 3D view
    ("CompositeVertex", "vs_6_0", "VsMain", ["VERTEX", "COMPOSITE"]),
    ("CompositeFragment", "ps_6_0", "PsMain", ["FRAGMENT", "COMPOSITE"]),
    ("FxSceneVertex", "vs_6_0", "VsMain", ["VERTEX", "SCENE"], FX),
    ("FxSceneFragment", "ps_6_0", "PsMain", ["FRAGMENT", "SCENE"], FX),
    ("FxQuadVertex", "vs_6_0", "VsMain", ["VERTEX"], FX),
    ("FxQuadFragment", "ps_6_0", "PsMain", ["FRAGMENT"], FX),
]


def compile_one(dxc, profile, entry, defines, spirv, out, src):
    args = [dxc, "-T", profile, "-E", entry, "-O3", "-Fo", out, src]
    for d in defines:
        args[1:1] = ["-D", d]
    if spirv:
        args[1:1] = ["-spirv", "-fspv-target-env=vulkan1.0", "-fvk-use-dx-layout"]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"dxc failed ({' '.join(args)}):\n{r.stdout}{r.stderr}")
    with open(out, "rb") as f:
        return f.read()


def array(name, data):
    lines = [f"    inline constexpr unsigned char {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 24):
        lines.append("        " + ", ".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
    lines.append("    };")
    return "\n".join(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--dxc", default=shutil.which("dxc") or "dxc", help="the DXC to use (one that makes SPIR-V)")
    a = p.parse_args()
    parts = []
    with tempfile.TemporaryDirectory() as tmp:
        for stage, profile, entry, define, *src in STAGES:
            for fmt, spirv in (("Spirv", True), ("Dxil", False)):
                data = compile_one(a.dxc, profile, entry, define, spirv, os.path.join(tmp, f"{stage}{fmt}.bin"), src[0] if src else SRC)
                parts.append(array(f"{stage}{fmt}", data))
                print(f"{stage} {fmt}: {len(data)} bytes")
    text = ("// Made by tools/build_shaders.py from Walk3D.hlsl and Fx3D.hlsl: don't edit, run it again.\n"
            "#pragma once\n\nnamespace wow::gpu3d::shaders\n{\n" + "\n".join(parts) + "\n}\n")
    with open(OUT, "w", newline="\n") as f:
        f.write(text)
    print("written", os.path.relpath(OUT, ROOT))


if __name__ == "__main__":
    main()
