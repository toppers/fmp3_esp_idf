#!/usr/bin/env python3
"""TOPPERS ロゴ（GIF）を Tab5 デモ用の RGB565 C 配列へ変換する。

使い方:
  python3 convert_logo.py <in.gif> <out_dir>            生成（logo_rgb565.c/.h を書く）
  python3 convert_logo.py <in.gif> <out_dir> --check    生成し直した内容とファイルを比べる（違えば rc=1）
  python3 convert_logo.py <in.gif> <out_dir> --preview <out.png>
                                                         RGB565 から戻した画像を PNG で出す（目視確認用）
  追加の引数（2026-11-17、Cardputer 用）:
    --scale <num>/<den>   拡大率（既定 2/1＝Tab5 縦置き）
    --name <配列名>        出力ファイル名と配列名（既定 logo_rgb565）。既定以外では
                          マクロ名が <NAME から _RGB565 を除いた大文字>_W/_H になる

変換: RGBA へ展開 -> 透過部分を白に合成 -> LANCZOS で 2 倍（縦置き 720px 幅に収める） -> RGB565（uint16_t、
M5GFX の pushImage(…, const uint16_t*) がそのまま受け取る非スワップの値）。
"""
import sys
from PIL import Image

SCALE = (2, 1)
NAME = "logo_rgb565"


def to_rgb565_pixels(gif_path, scale=SCALE):
    im = Image.open(gif_path).convert("RGBA")
    bg = Image.new("RGBA", im.size, (255, 255, 255, 255))
    im = Image.alpha_composite(bg, im).convert("RGB")
    num, den = scale
    im = im.resize((im.width * num // den, im.height * num // den), Image.LANCZOS)
    px = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for (r, g, b) in im.getdata()]
    return im.width, im.height, px


def render(w, h, px, name=NAME):
    pre = "LOGO" if name == NAME else name.upper().replace("_RGB565", "")
    hdr = (
        "/*\n"
        " *  TOPPERS ロゴ（RGB565）。convert_logo.py の生成物——手で編集しないこと。\n"
        " *  出典は同じディレクトリの PROVENANCE.md。\n"
        " */\n"
        f"#ifndef {name.upper()}_H\n#define {name.upper()}_H\n\n"
        "#include <stdint.h>\n\n"
        f"#define {pre}_W {w}\n#define {pre}_H {h}\n\n"
        f"extern const uint16_t {name}[{pre}_W * {pre}_H];\n\n"
        f"#endif /* {name.upper()}_H */\n"
    )
    lines = [
        "/*\n *  TOPPERS ロゴ（RGB565）。convert_logo.py の生成物——手で編集しないこと。\n */\n",
        f'#include "{name}.h"\n\n',
        f"const uint16_t {name}[{pre}_W * {pre}_H] = {{\n",
    ]
    for i in range(0, len(px), 16):
        lines.append("\t" + ", ".join(f"0x{v:04x}" for v in px[i:i + 16]) + ",\n")
    lines.append("};\n")
    return hdr, "".join(lines)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    gif, out = argv[1], argv[2]
    scale, name = SCALE, NAME
    if "--scale" in argv:
        n, d = argv[argv.index("--scale") + 1].split("/")
        scale = (int(n), int(d))
    if "--name" in argv:
        name = argv[argv.index("--name") + 1]
    w, h, px = to_rgb565_pixels(gif, scale)
    hdr, src = render(w, h, px, name)
    if "--preview" in argv:
        dst = argv[argv.index("--preview") + 1]
        im = Image.new("RGB", (w, h))
        im.putdata([(((v >> 11) & 31) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3) for v in px])
        im.save(dst)
        print(f"preview: {dst}")
        return 0
    hpath, cpath = f"{out}/{name}.h", f"{out}/{name}.c"
    if "--check" in argv:
        ok = True
        for path, want in ((hpath, hdr), (cpath, src)):
            try:
                have = open(path, encoding="utf-8").read()
            except OSError:
                have = None
            if have != want:
                print(f"MISMATCH: {path}")
                ok = False
        print("logo check: " + ("MATCH" if ok else "DIFF"))
        return 0 if ok else 1
    open(hpath, "w", encoding="utf-8").write(hdr)
    open(cpath, "w", encoding="utf-8").write(src)
    print(f"wrote {hpath} {cpath} ({w}x{h}, {len(px)} pixels)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
