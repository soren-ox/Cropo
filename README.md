<p align="center">
  <img src="./cropo.png" width="104" height="104" alt="Cropo app icon">
</p>
<h1 align="center">Cropo</h1>
<p align="center"><strong>Capture a region. Mark it up. Keep it in view.</strong></p>
<p align="center">
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9/Cropo-0.5.9-LiquidGlass.zip"><img src="./download-windows.svg" width="284" height="52" alt="Download Cropo for Windows x64 (ZIP)"></a>
</p>
<p align="center">
  <strong>v0.5.9 preview</strong> · Windows 10 / 11 x64 · Portable ZIP · 71.6 MiB
  <br>
  <a href="https://soren-ox.github.io/Cropo/">Download page</a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/download/v0.5.9/Cropo-0.5.9-source.zip"><strong>Download application source (ZIP)</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/releases/tag/v0.5.9">Release notes and SHA-256</a>
</p>
<p align="center">
  <a href="./Cropo-0.5.9-motion.mp4"><strong>▶ Watch the 22-second demo</strong></a>
  &nbsp; · &nbsp;
  <a href="https://github.com/soren-ox/Cropo/raw/refs/heads/main/Cropo-0.5.9-motion.mp4">Download MP4 (4.8 MB)</a>
</p>

Cropo is a screenshot and screen recording tool for Windows 10 and 11. Pin a reference above your work, draw on it, or copy text from an image without leaving your desktop.

**Get started.** Extract the entire ZIP to a writable folder, open `Cropo-0.5.9`, and run `Cropo.exe`. No installer is required. The interface is in Chinese. To upgrade, quit Cropo from the system tray and back up your existing `data` folder first.

**Build from source.** Download [Cropo-0.5.9-source.zip](https://github.com/soren-ox/Cropo/releases/download/v0.5.9/Cropo-0.5.9-source.zip) for the complete C++ and Qt project, resources, tests, and third-party notices. You can also [browse the code](framecap/src), read the [build instructions](framecap/README.md), or review the [third-party notices](framecap/THIRD_PARTY.md). The automatic GitHub archives contain the files in this repository at the tagged commit.

## Liquid Glass in motion

**Liquid Glass · v0.5.9 preview** &nbsp; / &nbsp; 960 × 856 &nbsp; / &nbsp; 40 fps &nbsp; / &nbsp; Silent · Chinese interface

Watch the colored bands bend at the edges of the panel as the black logo turns. The demo then moves through shortcut settings, the motion and transparency controls, the annotation toolbar, and the tray menu.

<p align="center"><a href="./Cropo-0.5.9-motion.mp4"><img src="./preview.png" alt="Cropo refracting colored bands behind its main panel" width="640"></a></p>

## From capture to reference

- **Capture and annotate.** Select a window or draw a region, then add arrows, shapes, freehand marks, or text. The glass controls stay out of the exported image.
- **Pin and revisit.** Keep an image above other windows, adjust its opacity, and reopen it from a local history organized into groups.
- **Extract text.** Copy words from a screenshot with Windows OCR. Recognition runs on the device.
- **Record a region.** Save a selected area as a silent H.264 MP4 at 30 fps, including the pointer.

## Behind the glass

Cropo samples the background beneath each panel and bends it near the rounded edges. Text and icons are drawn separately so they stay sharp as the background moves. The interface uses Qt Widgets and Direct3D 11, with a software fallback.

The visual design draws on the [Liquid Glass UI design system](https://liquidglass.onemorethink.dev/docs) and its [component examples](https://github.com/bilalgursen/liquid-glass). The Latin typeface is [Geist](https://github.com/vercel/geist-font).

## Contributors

<p>
  <a href="https://github.com/soren-ox"><img src="https://avatars.githubusercontent.com/u/290888445?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@soren-ox</strong></a>
  &nbsp; &nbsp;
  <a href="https://github.com/xwdeth-prog"><img src="https://avatars.githubusercontent.com/u/342833483?v=4&amp;s=80" width="32" height="32" align="middle" alt=""> <strong>@xwdeth-prog</strong></a>
</p>
