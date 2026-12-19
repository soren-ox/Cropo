<p align="center">
  <img src="./cropo.png" width="104" height="104" alt="Cropo app icon">
</p>
<h1 align="center">Cropo</h1>
<p align="center"><strong>Capture a region. Translate the text. Pin the result.</strong></p>
<p align="center">
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9-winter/Cropo-0.5.9-Winter-Windows-x64.zip"><img src="./download-windows.svg" width="284" height="52" alt="Download Cropo for Windows x64 (ZIP)"></a>
</p>
<p align="center">
  <strong>0.5.9 · Winter Preview</strong> · Windows 10 / 11 x64 · Portable ZIP · 193.3 MiB
  <br>
  <a href="https://soren-ox.github.io/Cropo/">Download page</a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9-winter/Cropo-0.5.9-Winter-source.zip"><strong>Application source (7.6 MiB)</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/tag/v0.5.9-winter">Release notes and SHA-256</a>
</p>

Cropo is a portable Windows screenshot and recording tool with a Chinese interface. Capture a window, write directly on the image, or keep a reference above your other apps. Text recognition and English-to-Chinese translation run on your computer.

<p align="center">
  <a href="./Cropo-0.5.9-winter.mp4"><img src="./winter-preview.png" alt="A black rotating Cropo logo with a red velvet hat and illuminated bulbs above the capture button" width="640"></a>
  <br>
  <a href="./Cropo-0.5.9-winter.mp4"><strong>▶ Winter preview · 8 seconds</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/raw/refs/heads/main/Cropo-0.5.9-winter.mp4">Download MP4</a>
  &nbsp; · &nbsp;
  <a href="./Cropo-0.5.9-motion.mp4">Original Liquid Glass demo · 22 seconds</a>
</p>

The winter demo uses Cropo’s renderer, a sample page and prepared translations to show the animation. The app uses local OCR and an offline translation model on your own screenshots.

## What’s new in the Winter Preview

- **Translate in place.** Select English text and click **文/A**. Cropo covers the original words and places editable Simplified Chinese text in the same area. Double-click a line to correct it or press **Ctrl+Z** to undo the whole translation. Check small text and patterned backgrounds before sharing.
- **Choose an OCR language.** Press **Ctrl+Shift+O** to extract text, select a language and copy the result. Available languages depend on Windows OCR and optional Tesseract. The portable ZIP includes the translation model, runtime and English, Japanese and Korean Tesseract data. Install Tesseract separately to use that engine.
- **Control pin borders and shadows.** Both are **off by default**. Under **截图与录屏**, turn on **置顶贴图描边与阴影** to show them together. The tray menu offers the same switch under **截图增强**. It applies to open pins immediately and persists across restarts. Neither effect appears in copied or exported images.
- **Type directly on the image.** Press **T** to add a label without a white box. **Ctrl+Enter** commits the text and **Esc** cancels the edit.
- **Start selecting immediately.** A ripple spreads from the pointer when capture starts. Drag at any time to interrupt it. OCR and translation use the same effect, and setting motion strength to zero turns it off.
- **Turn the winter logo.** Drag the black mark to rotate it. The velvet hat uses 13 pre-rendered views with seven independently animated lights. Snow and lights pause when the home panel is hidden.

## Get started

1. Extract the entire [Windows ZIP](https://github.com/soren-ox/Cropo/releases/download/v0.5.9-winter/Cropo-0.5.9-Winter-Windows-x64.zip) to a writable folder. Open `Cropo-0.5.9` and run `Cropo.exe`. Keep the DLLs, plug-ins and `tools/` folder together.
2. Press **Ctrl+Shift+A** by default. Drag to select a region or click a window. Press **Enter** to copy, **Ctrl+S** to save a PNG or **Ctrl+T** to pin it.
3. Use **Alt + mouse wheel** to adjust pin opacity. Reopen captures from local history, organize them into groups, or record a region as a silent 30 fps H.264 video.

**Upgrading from the earlier 0.5.9 preview?** Both builds display 0.5.9. Choose the ZIP with **Winter** in its name. Quit Cropo from the tray, back up the entire `data/` folder and keep it alongside the new executable to retain shortcuts, history and pins.

## Build from source

The [application source ZIP](https://github.com/soren-ox/Cropo/releases/download/v0.5.9-winter/Cropo-0.5.9-Winter-source.zip) includes the C++20 and Qt 6.8.3 project, resources, tests and build scripts. The [build guide](framecap/README.md) explains how to prepare the translation runtime and recording backend. Model weights and compiled dependencies are downloaded separately during setup. See the [source](framecap/src) and [third-party notices](framecap/THIRD_PARTY.md) for details.

## Behind the glass

Cropo samples the background beneath each panel and bends it near the rounded edges. Text and icons are drawn separately so they stay sharp as the background moves. The interface uses Qt Widgets and Direct3D 11, with a software fallback.

The visual design draws on the [Liquid Glass UI design system](https://liquidglass.onemorethink.dev/docs) and its [component examples](https://github.com/bilalgursen/liquid-glass). The Latin typeface is [Geist](https://github.com/vercel/geist-font).

## Contributors

<p>
  <a href="https://github.com/soren-ox"><img src="https://avatars.githubusercontent.com/u/290888445?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@soren-ox</strong></a>
  &nbsp; &nbsp;
  <a href="https://github.com/xwdeth-prog"><img src="https://avatars.githubusercontent.com/u/342833483?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@xwdeth-prog</strong></a>
</p>
