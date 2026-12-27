#!/usr/bin/env python3
"""Read-only LSFG source sanity checks. Does not compile, write files, or create artifacts."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
errors = []
checks = 0

def require(ok, message):
    global checks
    checks += 1
    if not ok:
        errors.append(message)

def read(path):
    p = ROOT / path
    require(p.is_file(), f"missing required source: {path}")
    return p.read_text(encoding="utf-8") if p.is_file() else ""

def balanced(source, label):
    # Remove comments and quoted strings before checking delimiter balance.
    source = re.sub(r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", "", source, flags=re.S)
    for left, right in (("{", "}"), ("(", ")"), ("[", "]")):
        depth = 0
        for ch in source:
            if ch == left:
                depth += 1
            elif ch == right:
                depth -= 1
                if depth < 0:
                    require(False, f"{label}: unmatched {right}")
                    return
        require(depth == 0, f"{label}: unbalanced {left}{right}")

def main():
    workflows = sorted((ROOT / ".github/workflows").glob("*.yml")) + sorted((ROOT / ".github/workflows").glob("*.yaml"))
    require(bool(workflows), "no GitHub Actions workflows found")
    for p in workflows:
        yml = p.read_text(encoding="utf-8")
        require(not re.search(r"(?m)^  (?:push|pull_request|pull_request_target):\s*(?:#.*)?$", yml),
                f"{p.relative_to(ROOT)}: automatic push/PR trigger is not allowed")
        require("workflow_dispatch:" in yml, f"{p.relative_to(ROOT)}: expected manual workflow trigger")

    shader = read("dm/gfx/nvn/overlay/ls_hud.comp")
    header = read("dm/gfx/nvn/overlay/ls_hud_spv.h")
    lsfg = read("dm/gfx/nvn/nvn_lsfg.h")
    vk = read("dm/gfx/nvn/nvn_vk.c")
    make = read("dm/android/Makefile.host")
    generator = read("dm/gfx/nvn/overlay/build_comp_spv.sh")

    balanced(shader, "ls_hud.comp")

    # GLSL descriptor bindings must match the six descriptors written by ls_hud_write().
    for binding in range(6):
        require(bool(re.search(rf"binding\s*=\s*{binding}\b", shader)),
                f"shader is missing descriptor binding {binding}")
    require("VkDescriptorSetLayoutBinding b[6]" in lsfg and "bindingCount = 6" in lsfg,
            "C descriptor-set layout does not expose exactly six bindings")
    require("VkDescriptorImageInfo ii[6]" in lsfg and "for (uint32_t j = 0; j < 6; j++)" in lsfg,
            "C descriptor writer does not populate all six shader bindings")
    require("g->sprev.img ? g->sprev.view : g->c[1 - i].view" in lsfg,
            "binding 5 is not wired to previous-scene history/fallback")
    require("textureLod(prev, p0, 0.0)" in shader and "binding = 5" in shader,
            "previous-scene sampler is not consumed by the shader")

    # C push constants: 112 bytes = 8 + 16 + 8 + 8 + 64 + 8.
    require(bool(re.search(r"VkPushConstantRange\s+hpr\s*=\s*\{\s*VK_SHADER_STAGE_COMPUTE_BIT,\s*0,\s*112\s*\}", lsfg)),
            "Vulkan push-constant range is not 112 bytes")
    require("float m[16]" in lsfg and "float pad[2]" in lsfg and "uint32_t cflags" in lsfg,
            "C push-constant payload no longer matches the shader's matrix/flags fields")
    require("mat4 prevFromCur" in shader and "uint cflags" in shader,
            "GLSL push-constant layout is missing camera fields")

    # The camera reprojection samples both endpoint images along the same motion vector.
    require("vec2 v0 = uv - u0, v1 = uv - u1;" in shader,
            "camera displacement is not derived from current minus reprojected-previous UV")
    require("uv + (1.0 - pc.t) * v0" in shader and "uv - pc.t * v0" in shader,
            "camera endpoint sampling equations changed unexpectedly")
    require("uv + (1.0 - pc.t) * v1" in shader and "uv - pc.t * v1" in shader,
            "alternate clip-Y endpoint sampling equations changed unexpectedly")

    # Full-resolution scene history must be preserved before it is overwritten.
    old_copy = "vkCmdCopyImage(cb, ls->sfull.img, VK_IMAGE_LAYOUT_GENERAL, ls->sprev.img"
    new_copy = "vkCmdCopyImage(cb, g_hp_simg, VK_IMAGE_LAYOUT_GENERAL, ls->sfull.img"
    require(old_copy in vk and new_copy in vk and vk.index(old_copy) < vk.index(new_copy),
            "previous full-resolution scene is not copied before current scene replaces it")
    require("if (!hf && ls->sfull.img)" in vk,
            "non-HUD-free path does not populate the full-resolution scene image")
    require("ha = !hf && gen && ls_hud_ok(ls) && ls->zon && ls->zfresh && !ls->hdis;" in vk,
            "reduced-flow head-guard eligibility has regressed")
    require("ls->w != (uint32_t)cw || ls->h != (uint32_t)ch" in vk,
            "reduced-flow ingest path is missing")

    # Shader source -> generated header is a mandatory build dependency.
    require("ls_hud.comp" in generator and "ls_hud_rgba8" in generator and "ls_hud_rgb10_a2" in generator
            and "ls_hud_rgba16f" in generator, "SPIR-V generator omits one or more LSFG output variants")
    require("$(LSHUD): force_lshud" in make and "$(OUT)/obj/gfx/nvn/nvn_vk.o: $(LSHUD)" in make,
            "Android Vulkan object is not wired to regenerated LSFG shader headers")
    require("ls_hud_comp_spv" in header and "ls_hud_rgba8_comp_spv" in header
            and "ls_hud_rgb10_a2_comp_spv" in header and "ls_hud_rgba16f_comp_spv" in header,
            "generated SPIR-V header is missing a format variant")

    for path in (
        "dm/gfx/nvn/overlay/ls_hud.comp",
        "dm/gfx/nvn/nvn_lsfg.h",
        "dm/gfx/nvn/nvn_vk.c",
        "dm/android/Makefile.host",
        "dm/gfx/nvn/overlay/build_comp_spv.sh",
    ):
        text = read(path)
        require(not any(line.rstrip("\r\n").endswith((" ", "\t")) for line in text.splitlines(keepends=True)),
                f"{path}: trailing whitespace")

    if errors:
        print(f"LSFG sanity: FAIL ({checks} checks, {len(errors)} failures)")
        for error in errors:
            print(f" - {error}")
        return 1
    print(f"LSFG sanity: PASS ({checks} read-only source checks; no build/output files created)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
