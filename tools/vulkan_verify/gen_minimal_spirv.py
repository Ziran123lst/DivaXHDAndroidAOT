#!/usr/bin/env python3
"""生成测试用极小 SPIR-V 头文件 minimal_spirv.h。

用 glslangValidator 把三段最小 GLSL 编译为 SPIR-V（compute/vertex/fragment），
经 spirv-val 校验后转成 C uint32 数组。这样 vkCmd 分派测试不依赖游戏 shader，
也不依赖运行时 glslang——产物已入库，本脚本仅用于可复现地再生成。

用法: python3 tools/vulkan_verify/gen_minimal_spirv.py
前置: glslangValidator, spirv-val 在 PATH 中。
"""
import os
import struct
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "minimal_spirv.h")

GLSL = {
    "Compute": """#version 450
layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;
void main() { }
""",
    "Vertex": """#version 450
void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }
""",
    "Fragment": """#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(1.0, 0.0, 0.0, 1.0); }
""",
}


def compile_one(src: str, stage: str, tmp: str) -> bytes:
    gpath = os.path.join(tmp, "min." + stage)
    spath = os.path.join(tmp, "min_" + stage + ".spv")
    with open(gpath, "w") as f:
        f.write(src)
    subprocess.run(["glslangValidator", "-V", gpath, "-o", spath], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(["spirv-val", spath], check=True)
    with open(spath, "rb") as f:
        return f.read()


def main() -> None:
    lines = [
        "// 测试用极小 SPIR-V（glslang 从最小 GLSL 编译，spirv-val 已校验）。",
        "// 由 tools/vulkan_verify/gen_minimal_spirv.py 生成；勿手改。",
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
    ]
    with tempfile.TemporaryDirectory() as tmp:
        for name, stage in (("Compute", "comp"), ("Vertex", "vert"), ("Fragment", "frag")):
            data = compile_one(GLSL[name], stage, tmp)
            assert len(data) % 4 == 0
            words = struct.unpack("<%dI" % (len(data) // 4), data)
            lines.append("static const uint32_t kMin%sSpirv[] = {" % name)
            for i in range(0, len(words), 8):
                lines.append("  " + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",")
            lines.append("};")
            lines.append("static const size_t kMin%sSpirvWords = %d;" % (name, len(words)))
    with open(OUT, "w") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote %s (%d bytes)" % (OUT, os.path.getsize(OUT)))


if __name__ == "__main__":
    main()
