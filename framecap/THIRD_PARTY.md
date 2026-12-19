# 第三方依赖

Cropo 使用以下第三方组件，应用源码随交付提供。Qt 使用 DLL 动态链接；可用接口兼容的修改版本替换 DLL，也可从应用源码重新编译。允许为调试第三方库的修改而进行逆向工程。

- **Qt 6.8.3**：Qt Core、Gui、Widgets、Network 和相关 Qt Base 插件。Copyright (C) The Qt Company Ltd. and other contributors. 使用 LGPL v3 选项；正文位于 `licenses/LGPL-3.0-only.txt`、`licenses/GPL-3.0-only.txt`。Qt 自带第三方组件、版权和许可证信息另见随包保留的 Qt SBOM。
- **GCC / libstdc++ / libgcc 13.1.0**：GNU GPL v3 与 GCC Runtime Library Exception 3.1。原始许可副本位于 `licenses/gcc/`。
- **MinGW-w64 winpthreads**：原始许可及版权文本位于 `licenses/winpthreads/COPYING`。
- **MinGW-w64 运行时**：版权及许可副本位于 `licenses/mingw-w64/`。

`licenses/qtbase/` 保留 Qt Base v6.8.3 的许可证正文；`licenses/qtbase-NOTICES.txt` 按官方 SBOM 列出组件版本、版权和许可表达式。SBOM 覆盖整个 Qt Base SDK，包含没有随本程序分发的工具和模块，因此不能把其中所有项目视为本程序的运行依赖。此分发选择 Qt 的 LGPL 选项；保留其他许可证文本用于对应组件和来源追踪。

Qt 的未修改二进制来自 Qt 官方在线安装仓库，经 aqtinstall 下载。对应 Qt Base 源码为 [qtbase v6.8.3](https://github.com/qt/qtbase/tree/v6.8.3)，完整源归档在 [Qt 6.8.3 官方源归档](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/)。Qt 的第三方组件许可说明可在其 `src/3rdparty/` 及官方许可文档中查阅。

Qt 附带许可证副本读取自上述固定标签，LGPL 文本 blob 为 `65c5ca88a67c30becee01c5a8816d964b03862f9`，GPL 文本 blob 为 `94a9ed024d3859793618152ea559a168bbcbb5e2`。

GCC 源码：[GCC 13.1.0](https://ftp.gnu.org/gnu/gcc/gcc-13.1.0/)。MinGW 工具链来自 `tools_mingw1310 / qt.tools.win64_mingw1310`，原始 `build-info.txt` 随包保留以说明版本和构建来源。

## 选区录屏后端

FFmpeg 为独立进程，通过 stdin/stdout 与 Cropo 通讯，未链接到应用。开发版配套 `tools/ffmpeg.exe` 来自 BtbN 的 win64 LGPL 构建，版本 N-127941-g303510f9d1-20261022；启用 LGPL v3，未启用 GPL 选项。许可证、构建参数、原始下载地址与 SHA256 位于 `licenses/ffmpeg/`。可自行替换兼容的 FFmpeg（需 gdigrab、h264_mf 与 MP4 支持），不影响截图和贴图。

FFmpeg 对应源码：[303510f9d1](https://github.com/FFmpeg/FFmpeg/tree/303510f9d1)。构建脚本及依赖版本由 [BtbN FFmpeg-Builds](https://github.com/BtbN/FFmpeg-Builds) 提供。Windows OCR 与 H.264 Media Foundation 编码器使用本机系统组件，未随包分发 Windows 组件。

## 本地识别与英译中

语言运行时位于 `tools/translate/`。构建脚本 [prepare_language.py](tools/prepare_language.py) 记录了下载地址、版本和 SHA-256。Cropo 将识别出的英文行通过标准输入交给本地进程，使用 CPU 推理，随后在 Qt 中定位并绘制译文。

- **英译中模型**　使用 [Argos Translate 的 English → Chinese 1.9 模型包](https://argos-net.com/v1/translate-en_zh-1_9.argosmodel) 中的分词器和翻译模型。原始 OPUS 模型采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。Cropo 提取推理所需文件，未修改模型权重。原始说明与元数据保留在 `en_zh/README.md` 和 `en_zh/metadata.json`。引用 Jörg Tiedemann and Santhosh Thottingal (2020), [“OPUS-MT — Building open translation services for the World”](https://aclanthology.org/2020.eamt-1.61/), Proceedings of the 22nd Annual Conference of the European Association for Machine Translation, Lisbon, Portugal.
- **Tesseract 识别数据**　[官方 tessdata_fast 4.1.0](https://github.com/tesseract-ocr/tessdata_fast/tree/4.1.0) 的英文、日文和韩文模型分别保留为 `tessdata/eng.traineddata`、`tessdata/jpn.traineddata` 和 `tessdata/kor.traineddata`，采用 Apache License 2.0。Tesseract 可执行程序为可选的本机依赖。
- **[Python 3.12.10](https://www.python.org/downloads/release/python-31210/)**　Windows x64 嵌入式发行版，PSF 及相关许可见 `tools/translate/LICENSE.txt`。
- **[SentencePiece 0.2.1](https://github.com/google/sentencepiece/tree/v0.2.1)**　分词器，采用 Apache License 2.0。许可全文见 [licenses/qtbase/Apache-2.0.txt](licenses/qtbase/Apache-2.0.txt)。
- **[CTranslate2 4.6.0](https://github.com/OpenNMT/CTranslate2/blob/v4.6.0/LICENSE)**　翻译推理引擎，采用 MIT 许可。Copyright (c) 2018- SYSTRAN. Copyright (c) 2019- The OpenNMT Authors. 许可全文见 [licenses/qtbase/MIT.txt](licenses/qtbase/MIT.txt)。
- **NumPy 2.2.6、PyYAML 6.0.3、setuptools 78.1.1**　保留各自发行包中的 `*.dist-info/` 元数据和许可。NumPy 及随附组件的声明见 `numpy-2.2.6.dist-info/LICENSE.txt`，PyYAML 和 setuptools 的 MIT 许可见其各自的 `*.dist-info/licenses/LICENSE`。

## Geist

界面内嵌 [Geist](https://github.com/vercel/geist-font) 字体，使用 SIL Open Font License 1.1，许可全文见 [licenses/geist/OFL.txt](licenses/geist/OFL.txt)。

## Liquid Glass UI

卡片、按钮、勾选框、滑杆和开关的外观与运动参数参考 [Liquid Glass UI](https://liquidglass.onemorethink.dev/docs) 和 [公开的组件示例](https://github.com/bilalgursen/liquid-glass)。本程序以 Qt、C++ 和 HLSL 实现这些视觉效果。
