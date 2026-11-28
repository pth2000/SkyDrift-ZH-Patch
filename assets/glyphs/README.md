# 简体中文字形轮廓

`Normal.json`、`Medium.json` 和 `Bold.json` 是从 Noto Sans SC 的常规、中等和粗体实例提取并转换的字形轮廓。每份 JSON 用十进制 Unicode 码位作为键。`advance` 是字宽，`contours` 是轮廓点的 `[x1, y1, x2, y2, …]` 序列，坐标以每 em 20,480 单位记录。曲线已转换为直线段，重新构建时无需安装字体。

字形数据沿用 [SIL Open Font License 1.1](../../licenses/OFL-NotoSansSC.txt)。上游字体可在 [Noto CJK 项目](https://github.com/notofonts/noto-cjk) 获取。
