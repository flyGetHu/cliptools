# 应用图标

`app-icon.png` 是透明背景的主图，由内置 imagegen 生成。紫色圆角底承接现有界面；白色 C 代表 cliptools，薄荷色独立模块表达多个内置工具。粗轮廓用于保持小尺寸辨识度。

仓库根目录运行 `pnpm icons:generate`，通过项目已有的 Tauri CLI 导出 Windows ICO、macOS ICNS 与各尺寸 PNG。中间产物位于忽略的 `src-tauri/target/icon-export`，仅桌面资源复制到本目录。应用打包使用 `tauri.conf.json` 中已有的图标路径，托盘复用应用默认图标。重新构建应用后生效。

## 生成提示词

```text
Use case: logo-brand. Create ONE finished production desktop application icon for cliptools, a lightweight local-first keyboard-driven toolbox with bundled clipboard history, JSON editor and HTTP debugger. The brand means a few essential tools, instantly accessible. It is no longer a clipboard-only application.
Asset: a square 1024 x 1024 transparent PNG application icon, front-on, no perspective. Transparent outer corners with real alpha, NOT a checkerboard drawing. A single generous rounded-square indigo/violet tile, almost filling the canvas with a 5% transparent safe margin, radius approximately 22% of tile width. Base indigo #5855E7 with only a very restrained lighter upper edge; otherwise clean flat color.
Mark: an original, extremely simple, bold white geometric open C monogram, subtly evoking a shortcut key or a compact container for modular tools. Build the C as a thick continuous rounded bracket with long top and bottom arms, open on the right; very spacious negative space, optical balance. Place ONE small mint rounded square #A8F0D0 detached in the open upper-right area, aligned precisely with the top arm, separated by a deliberate clean gap. This single detachable module signals built-in tools. The combined white bracket and mint module should occupy about 58% of the canvas width and height. Very thick structural strokes and simple silhouette readable even at 16 and 32 pixels. The mark is centered optically with excellent spacing. Calm, precise, professional developer utility, not playful.
Constraints: only ONE icon, no multiple options, no presentation sheet, no lettering except the abstract C shape, no words, no caption, no tiny symbols, no clipboard illustration, no wrench, no gear, no lightning bolt, no puzzle connector, no existing company logos, no embellishments, no glossy 3D, no metal, no glass, no bevels, no excessive shadows, no floating background scene. Deliver the isolated actual icon asset, not an app screenshot or mockup.
```

生成主图实际尺寸为 1254 × 1254；Tauri 以实际尺寸缩放导出，不依赖提示词请求的尺寸。
