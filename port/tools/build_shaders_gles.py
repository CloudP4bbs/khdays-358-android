"""The renderer's shaders for the GLES 3.2 backend (the R36S and other handhelds without Vulkan): the SPIR-V the
port already carries in port/host/render/generated/*.h (build_shaders.py's output, committed) to GLSL ES 3.20 with
spirv-cross, as a table in port/host/render/generated/gles_shaders.h keyed by the SPIR-V's size and FNV-1a 64 hash.
The table is built from those committed SPIR-V bytes (not a fresh dxc run: another dxc version makes other bytes,
and the port hands SDL_GPU exactly the bytes in its headers). host/render/gles/gles_gpu.c looks the GLSL up by them.
    python port/tools/build_shaders_gles.py [name ...]
Needs spirv-cross and glslangValidator (Vulkan SDK); the header is committed: the build never runs this."""

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GENERATED = ROOT / "port" / "host" / "render" / "generated"
OUT = GENERATED / "gles_shaders.h"
WORK = ROOT / "build" / "port" / "shaders-gles"

# The interpolants GLSL ES has no "noperspective" for (GL_NV_shader_noperspective_interpolation is not on the Mali):
# the qualifier and its extension are dropped. Only the graphics shaders (native3d, not used by the GLES backend's
# compute paths) have them.
NOPERSPECTIVE = re.compile(r"^#extension GL_NV_shader_noperspective_interpolation.*\n", re.M)


def tool(name: str) -> str:
    sdk = os.environ.get("VULKAN_SDK")
    candidates = []
    if sdk:
        candidates.append(Path(sdk) / "Bin" / (name + ".exe"))
        candidates.append(Path(sdk) / "bin" / name)
    if not sdk and os.name == "nt":
        base = Path("C:/VulkanSDK")
        if base.is_dir():
            for d in sorted(base.iterdir(), reverse=True):
                candidates.append(d / "Bin" / (name + ".exe"))
    found = next((str(c) for c in candidates if c.exists()), None) or shutil.which(name)
    if not found:
        sys.exit(f"build_shaders_gles: {name} not found (install the Vulkan SDK and set VULKAN_SDK)")
    return found


def run(args):
    result = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        sys.exit(f"build_shaders_gles: {' '.join(args)}\n{result.stdout}{result.stderr}")
    return result


def fnv1a64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def c_string(text: str, chunk: int = 3500) -> str:
    """A C string literal (chained literals), split at line ends so no literal is huge."""
    out = []
    lines = text.split("\n")
    cur = []
    size = 0
    for i, line in enumerate(lines):
        piece = line + ("\n" if i + 1 < len(lines) else "")
        esc = (
            piece.replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("\t", "\\t")
            .replace("\r", "")
            .replace("\n", "\\n")
        )
        if size + len(esc) > chunk and cur:
            out.append('"' + "".join(cur) + '"')
            cur = []
            size = 0
        cur.append(esc)
        size += len(esc)
    if cur:
        out.append('"' + "".join(cur) + '"')
    return "\n    ".join(out)


def read_spirv(header: Path, name: str) -> bytes:
    text = header.read_text(encoding="utf-8")
    m = re.search(rf"static const unsigned char {re.escape(name)}\[\] = \{{(.*?)\}};", text, re.S)
    if not m:
        sys.exit(f"build_shaders_gles: {header.name} has no {name}[]")
    return bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(1)))


def main() -> int:
    cross, validator = tool("spirv-cross"), tool("glslangValidator")
    wanted = sys.argv[1:]
    WORK.mkdir(parents=True, exist_ok=True)
    entries = []
    for header in sorted(GENERATED.glob("*.h")):
        if header.name == "gles_shaders.h":
            continue
        text = header.read_text(encoding="utf-8")
        for name in re.findall(r"static const unsigned char (\w+)_spirv\[\]", text):
            if wanted and name not in wanted and name.rsplit("_", 1)[0] not in wanted:
                continue
            code = read_spirv(header, name + "_spirv")
            stage = name.rsplit("_", 1)[-1]
            if stage not in ("vs", "ps", "cs"):
                sys.exit(f"build_shaders_gles: {name}: unknown stage")
            spv = WORK / f"{name}.spv"
            glsl = WORK / f"{name}.glsl"
            spv.write_bytes(code)
            run([cross, str(spv), "--es", "--version", "320", "--output", str(glsl)])
            src = glsl.read_text(encoding="utf-8")
            if "noperspective" in src:
                src = NOPERSPECTIVE.sub("", src).replace("noperspective ", "")
                glsl.write_text(src, encoding="utf-8")
            gstage = {"vs": "vert", "ps": "frag", "cs": "comp"}[stage]
            check = run([validator, "-S", gstage, str(glsl)])
            ok = "ERROR" not in check.stdout and "ERROR" not in check.stderr
            entries.append((name, len(code), fnv1a64(code), src, ok))
            print(f"{name}: SPIR-V {len(code)} B, GLSL ES {len(src)} B{' (glslang: erro)' if not ok else ''}")
    body = [
        "/* Generated by port/tools/build_shaders_gles.py from the SPIR-V the port carries\n"
        " * (port/host/render/generated/*.h, build_shaders.py's output): each to GLSL ES 3.20 with\n"
        " * spirv-cross --es --version 320, keyed by the SPIR-V's size and FNV-1a 64 hash.\n"
        " * host/render/gles/gles_gpu.c looks a shader's GLSL up by the bytes SDL_GPU is given. */\n"
        "#ifndef KHDAYS_GLES_SHADERS_H\n#define KHDAYS_GLES_SHADERS_H\n\n"
        "typedef struct KhdaysGlesShaderEntry {\n    const char *name;\n    unsigned size;\n"
        "    unsigned long long hash;\n    const char *glsl;\n} KhdaysGlesShaderEntry;\n\n"
        "static const KhdaysGlesShaderEntry khdays_gles_shaders[] = {",
    ]
    for name, size, h, src, _ok in entries:
        body.append(f'    {{"{name}", {size}u, 0x{h:016x}ULL,\n    {c_string(src)}}},')
    body.append(
        "};\n#define KHDAYS_GLES_SHADER_COUNT (sizeof(khdays_gles_shaders) / sizeof(khdays_gles_shaders[0]))\n"
        "#endif\n"
    )
    OUT.write_text("\n".join(body), encoding="utf-8", newline="\n")
    print(f"{OUT.relative_to(ROOT)}: {len(entries)} shaders, {OUT.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
