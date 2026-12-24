#!/usr/bin/env python3
# Stage G HUI rope-package distribution artifacts.
#
# Regenerates, from the compiler's own metadata export:
#   stdlib-t-hui/组件元数据.json  (designer registry)
#   stdlib-t-hui/组件目录.md      (human-readable catalog)
#   stdlib-t-hui/绳包.json        (distribution manifest:
#                                  name/version/file table with
#                                  sha256 per file)
# Usage:
#   python3 tools/update-hui-rope.py [aster-binary]
#   python3 tools/update-hui-rope.py [aster-binary] --check
# --check regenerates into memory and fails (exit 1, naming the
# stale file) when a shipped artifact differs; check-hui-p1
# runs it so metadata/manifest can never drift from the rope
# sources silently. The rope copy shape for projects/hosts is
# 绳包/HuxerUI基本库/{绳包.json,README.md,组件元数据.json,
# 组件目录.md,源代码/*.t}; the compiler tree keeps the same
# files flat in stdlib-t-hui/ (源代码/ contents at top level).
import hashlib
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ROPE = ROOT / "stdlib-t-hui"
VERSION = "0.1.0"
SCHEMA_VERSION = 1
# Fixed distribution file set (compiler kHuiLibFiles order).
LIB_FILES = [
    "主题.t", "光栅.t", "动画.t", "呈现.t", "图标.t",
    "图片.t", "字形.t", "导航.t", "展示.t", "布局.t",
    "平台桥.t", "扩展.t", "按钮.t", "文本.t", "样式.t",
    "核心.t", "滚动.t", "语义.t", "桥传输.t", "输入.t",
    "选择.t",
]
EXTRA_FILES = ["README.md", "组件元数据.json", "组件目录.md"]


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def generate(binary: str):
    with tempfile.TemporaryDirectory() as tmp:
        meta_path = pathlib.Path(tmp) / "组件元数据.json"
        subprocess.run(
            [binary, "hui-metadata", "--hui", "-o", str(meta_path)],
            cwd=ROOT, check=True, capture_output=True, text=True)
        meta_bytes = meta_path.read_bytes()
    meta = json.loads(meta_bytes.decode("utf-8"))
    # Catalog: palette components grouped, with property/event
    # counts; abstract/internal listed separately so the
    # designer palette scope is explicit.
    lines = [
        "# HUI 组件目录（阶段 G，生成文件勿手改）",
        "",
        f"绳包版本 {VERSION}，元数据 schema {SCHEMA_VERSION}。"
        f"组件 {meta['组件数']} 个（可拖放 {meta['可拖放组件数']}），"
        f"属性 {meta['属性总数']} 条，事件 {meta['事件总数']} 条。"
        "完整属性 schema 见 `组件元数据.json`"
        "（`aster hui-metadata --hui` 导出）；"
        "重新生成：`python3 tools/update-hui-rope.py <aster>`。",
        "",
    ]
    groups = {}
    for comp in meta["组件注册表"]:
        groups.setdefault(comp["分组"], []).append(comp)
    for group in sorted(groups):
        lines.append(f"## {group}")
        lines.append("")
        lines.append("| 组件 | 父类 | 容器 | 属性 | 事件 | 说明 |")
        lines.append("|---|---|---|---|---|---|")
        for comp in groups[group]:
            mark = ""
            if comp["抽象"]:
                mark = "（抽象）"
            elif comp["内部"]:
                mark = "（内部）"
            lines.append(
                f"| {comp['名']}{mark} | {comp['父类']} | "
                f"{'是' if comp['容器'] else '否'} | "
                f"{len(comp['属性schema'])} | "
                f"{len(comp['事件集'])} | "
                f"{comp.get('说明', '')} |")
        lines.append("")
    catalog = ("\n".join(lines)).encode("utf-8")
    files = {}
    for name in LIB_FILES:
        files[f"源代码/{name}"] = (ROPE / name).read_bytes()
    files["README.md"] = (ROPE / "README.md").read_bytes()
    files["组件元数据.json"] = meta_bytes
    files["组件目录.md"] = catalog
    manifest = {
        "name": "HuxerUI基本库",
        "version": VERSION,
        "schemaVersion": SCHEMA_VERSION,
        "package": "结绳.HUI",
        "layout": "绳包/HuxerUI基本库/{绳包.json,README.md,"
                  "组件元数据.json,组件目录.md,源代码/*.t}",
        "compilerDiscovery": "--hui (绳包/HuxerUI基本库/源代码/ "
                             "or stdlib-t-hui/, missing file "
                             "fail-closed named)",
        "componentCount": meta["组件数"],
        "paletteCount": meta["可拖放组件数"],
        "files": [
            {"path": path, "bytes": len(data),
             "sha256": sha256(data)}
            for path, data in sorted(files.items())
        ],
    }
    manifest_bytes = (json.dumps(manifest, ensure_ascii=False,
                                  indent=2) + "\n").encode("utf-8")
    return {
        "组件元数据.json": meta_bytes,
        "组件目录.md": catalog,
        "绳包.json": manifest_bytes,
    }


def main() -> int:
    args = [a for a in sys.argv[1:] if a != "--check"]
    check = "--check" in sys.argv[1:]
    binary = args[0] if args else str(ROOT / "build" / "aster")
    if not pathlib.Path(binary).is_absolute():
        binary = str((ROOT / binary).resolve())
    artifacts = generate(binary)
    stale = []
    for name, data in artifacts.items():
        target = ROPE / name
        if check:
            if not target.exists() or target.read_bytes() != data:
                stale.append(name)
        else:
            target.write_bytes(data)
            print(f"wrote stdlib-t-hui/{name} ({len(data)} B)")
    if stale:
        print("FAIL stale HUI rope artifact(s): " +
              ", ".join(stale) +
              " (run python3 tools/update-hui-rope.py <aster>)",
              file=sys.stderr)
        return 1
    if check:
        print("PASS HUI rope artifacts fresh "
              "(组件元数据.json/组件目录.md/绳包.json)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
