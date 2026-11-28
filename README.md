# SkyDrift 简体中文汉化工具

为原版 SkyDrift PC 提供简体中文汉化的非官方工具。双击 `SkyDrift-Tool.exe` 即可安装汉化或还原原版。工具使用六个游戏资源的 SHA-256 校验支持范围，校验通过的非 Steam 版本也可以使用。

## 玩家用法

1. 退出游戏，将 `SkyDrift-Tool.exe` 放在 `SkyDrift.exe` 旁边。
2. 双击工具，点击 **安装汉化**。如果游戏可以选择语言，请选英语。
3. 若想恢复原版，退出游戏后重新打开工具，点击 **还原原版**。

运行补丁只需该程序。请保留工具生成的 `.skydrift-zh-original` 原版资源备份。自行构建不同译文的补丁时，请先用当前工具还原原版，再换用新工具。

## 从源码构建

准备 Node.js 22 或更新版本、解压后的 Zig 0.15.2 官方发行包、zlib 1.3.1 源码，以及原版游戏目录。构建命令使用 Windows 路径示例，可在命令提示符中执行。

```cmd
node tools/build.cjs --game "C:\Games\SkyDrift" --translations "translations\zh-CN.json" --zig "C:\Dev\zig\zig.exe" --zlib "C:\Dev\zlib-1.3.1"
```

`build/SkyDrift-Tool.exe` 是生成的 32 位 Win32 程序，可以直接复制到游戏目录。构建脚本校验并读取 `exports` 下的六个原版 `.exp` 资源，生成嵌入程序的补丁数据。支持的原版校验值在 [`tools/archives.json`](tools/archives.json)。

### 准备词表

用下面的命令从自己的游戏文件导出词表模板，然后填写 `zh`。留空的条目沿用原文。`%name%` 这一类占位符须保留原样。

```cmd
node tools/text.cjs export "C:\Games\SkyDrift" "translations\zh-CN.json"
```

[`translations/example.json`](translations/example.json) 演示了可以直接用于构建的 `key` 和 `zh` 字段。源码包包含示例词表和三种字重的字形数据。完整词表、原版游戏资源、生成的补丁均由构建者提供或生成。新增汉字时，构建器会报告附带字形中缺少的字符。

## 项目结构

| 路径 | 内容 |
| --- | --- |
| `src/` | Win32 界面、资源校验、备份及还原 |
| `tools/` | 词表导出、TACH 和 Scaleform 字体处理、补丁生成和编译 |
| `assets/glyphs/` | 简体中文字形轮廓与字宽 |
| `translations/` | 构建输入的示例 |

## 许可

本项目代码及文档采用 [MIT 许可](LICENSE)。字形轮廓基于 Noto Sans SC，适用 [SIL Open Font License 1.1](licenses/OFL-NotoSansSC.txt)。生成的工具静态链接 zlib，相应版权许可见 [zlib 许可](licenses/zlib.txt)。

SkyDrift 游戏及其资源的权利归各自权利人所有。
