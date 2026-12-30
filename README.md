<p align="center">
  <img src="./cropo.png" width="104" height="104" alt="Cropo app icon">
</p>
<h1 align="center">Cropo</h1>
<p align="center"><strong>Capture a region. Translate the text. Pin the result.</strong></p>
<p align="center">
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-Setup-x64.exe"><img src="./download-windows.svg" width="284" height="52" alt="Download the Cropo 0.5.9.2 installer for Windows x64"></a>
</p>
<p align="center">
  <strong>0.5.9.2</strong> · Windows 10 / 11 x64 · Setup EXE
  <br>
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-Windows-x64.zip"><strong>Portable ZIP</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-source.zip"><strong>Application source</strong></a>
  <br>
  <a href="https://soren-ox.github.io/Cropo/">Download page</a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/tag/v0.5.9.2">Release notes</a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/SHA256SUMS.txt">SHA-256 checksums</a>
  &nbsp; · &nbsp;
  <a href="#earlier-versions">Earlier versions</a>
</p>

Cropo is a Windows screenshot and recording tool with a Chinese interface. Capture a window, write directly on the image, or keep a reference above your other apps. Text recognition and English-to-Chinese translation run on your computer.

<p align="center">
  <a href="./Cropo-0.5.9.2-light.mp4"><img src="./daylight-preview.png" alt="Cropo’s light glass panel with a rotating black mark and four actions along the bottom" width="620"></a>
  <br>
  <a href="./Cropo-0.5.9.2-light.mp4"><strong>▶ Watch the new tab bar and themes · 7.6 seconds</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/raw/refs/heads/main/Cropo-0.5.9.2-light.mp4">Download MP4</a>
</p>

The demo uses a moving test background to show how the glass bends color at the edges. On your desktop, the panel picks up the windows behind it.

## What changed in 0.5.9.2

- **Light and dark themes.** The home panel opens in light mode by default. Click the moon or sun in the upper right to switch themes. Cropo remembers your choice. The black 3D logo returns without the winter decorations.
- **A sliding tab bar.** Click an action or hold and slide across Capture, Record, Paste and History. The lens follows your pointer. Release over an action to run it, or outside the bar to cancel. You can also move focus with the arrow keys and press Enter.
- **A shortcut for history.** Press **Ctrl+Shift+H** to reopen recent captures. Change or clear it under **全部快捷键 → 全局**. If the default combination is already assigned in Cropo, your existing binding takes priority.
- **Live glass while dragging.** The panel keeps sampling the background as you move it. The text and icons stay sharp, and the controls cast softer shadows.

## Capture and edit

- **Translate in place.** Select English text and click **文/A**. Cropo covers the original words and places editable Simplified Chinese text in the same area. Double-click a line to correct it or press **Ctrl+Z** to undo the whole translation. Check small text and patterned backgrounds before sharing.
- **Choose an OCR language.** Press **Ctrl+Shift+O** to extract text, select a language and copy the result. Available languages depend on Windows OCR and optional Tesseract. Both Setup and the portable ZIP include the translation model, runtime and English, Japanese and Korean Tesseract data. Install Tesseract separately to use that engine.
- **Control pin borders and shadows.** Both are **off by default**. Under **截图与录屏**, turn on **置顶贴图描边与阴影** to show them together. The tray menu offers the same switch under **截图增强**. It applies to open pins immediately and persists across restarts. Neither effect appears in copied or exported images.
- **Type directly on the image.** Press **T** to add a label without a white box. **Ctrl+Enter** commits the text and **Esc** cancels the edit.
- **Start selecting immediately.** A ripple spreads from the pointer when capture starts. Drag at any time to interrupt it. OCR and translation use the same effect, and setting motion strength to zero turns it off.
- **Rotate the logo.** Drag the black mark to turn it in 3D, or click it to start a capture. Drag an empty part of the panel to move the window.

## Get started

1. Run [Setup for Windows x64](https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-Setup-x64.exe) to install Cropo for your account. For portable use, extract the entire [Windows ZIP](https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-Windows-x64.zip) to a writable folder and run `Cropo-0.5.9.2/Cropo.exe`. Keep the DLLs, plug-ins and `tools/` folder together.
2. Press **Ctrl+Shift+A** by default. Drag to select a region or click a window. Press **Enter** to copy, **Ctrl+S** to save a PNG or **Ctrl+T** to pin it.
3. Use **Alt + mouse wheel** to adjust pin opacity. Reopen captures from local history, organize them into groups, or record a region as a silent 30 fps H.264 video.

## Upgrade without losing history

Quit Cropo from the system tray and back up the entire `data/` folder next to `Cropo.exe`. It contains your shortcuts, history, groups and pins.

- **Already installed?** Run the new Setup and keep the same installation folder. Setup replaces the program files and preserves `data/`.
- **Switching from the portable version?** Choose the writable folder that contains your existing `Cropo.exe` in Setup. If you install in a new folder instead, copy your backed-up `data/` next to the new `Cropo.exe` before the first launch.
- **Staying portable?** Extract the new ZIP and copy your backed-up `data/` next to the new executable before running it.

Setup is unsigned. In PowerShell, open your download folder and run the command below. Compare the result with the matching entry in [SHA256SUMS.txt](https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/SHA256SUMS.txt) before opening the installer.

```powershell
Get-FileHash .\Cropo-0.5.9.2-Setup-x64.exe -Algorithm SHA256
```

## Earlier versions

- [0.5.9.1 Performance Preview](https://github.com/soren-ox/Cropo/releases/tag/v0.5.9.1) introduced the Windows installer and improved pin dragging and history browsing.
- [0.5.9 Winter Preview](https://github.com/soren-ox/Cropo/releases/tag/v0.5.9-winter) added offline translation and the seasonal theme. [Watch the winter demo](./Cropo-0.5.9-winter.mp4) with a sample page and prepared translations.
- [0.5.9 Liquid Glass Preview](https://github.com/soren-ox/Cropo/releases/tag/v0.5.9) is the original release. [Watch the original demo](./Cropo-0.5.9-motion.mp4).

The two 0.5.9 previews share the same in-app version number.

## Build from source

The [application source ZIP](https://github.com/soren-ox/Cropo/releases/download/v0.5.9.2/Cropo-0.5.9.2-source.zip) includes the C++20 and Qt 6.8.3 project, resources, tests and build scripts. The [installer guide](framecap/installer/README.md) covers creating Setup from the portable ZIP. The [build guide](framecap/README.md) explains how to prepare the translation runtime and recording backend. Model weights and compiled dependencies are downloaded separately during setup. See the [source](framecap/src) and [third-party notices](framecap/THIRD_PARTY.md) for details.

## Behind the glass

Cropo samples the background beneath each panel and bends it near the rounded edges. Text and icons are drawn separately so they stay sharp as the background moves. The interface uses Qt Widgets and Direct3D 11, with a software fallback.

The visual design draws on the [Liquid Glass UI design system](https://liquidglass.onemorethink.dev/docs) and its [component examples](https://github.com/bilalgursen/liquid-glass). The Latin typeface is [Geist](https://github.com/vercel/geist-font).

## Contributors

<p>
  <a href="https://github.com/soren-ox"><img src="https://avatars.githubusercontent.com/u/290888445?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@soren-ox</strong></a>
  &nbsp; &nbsp;
  <a href="https://github.com/xwdeth-prog"><img src="https://avatars.githubusercontent.com/u/342833483?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@xwdeth-prog</strong></a>
</p>
