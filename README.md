<p align="center">
  <img src="docs/media/banner.png" width="100%" alt="BloodSnap. Capture, mark up, read, record. On the right, the Quick Actions panel from the macOS menu bar.">
</p>

<p align="center">
  <a href="https://github.com/margbug01/BloodSnap/releases/latest"><img src="https://img.shields.io/github/v/release/margbug01/BloodSnap?color=d70d37&label=download" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/macOS-14.4%2B-1b1f26" alt="macOS 14.4 or later">
  <img src="https://img.shields.io/badge/Windows-preview-1b1f26" alt="Windows preview">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-PolyForm%20Noncommercial-1b1f26" alt="PolyForm Noncommercial license"></a>
</p>

<p align="center">
  <a href="#install"><b>Install</b></a> &nbsp;·&nbsp;
  <a href="#shortcuts">Shortcuts</a> &nbsp;·&nbsp;
  <a href="#what-leaves-your-computer">Privacy</a> &nbsp;·&nbsp;
  <a href="#build-from-source">Build</a> &nbsp;·&nbsp;
  <a href="README.zh-CN.md">简体中文</a>
</p>

**BloodSnap** is a small native screenshot tool for macOS and Windows. Press <kbd>⌥</kbd> <kbd>A</kbd>, point at a card or a window, click, and start drawing. It also stitches long pages, reads text out of images and records the screen. The drawing geometry is written in [Blood](https://github.com/anomalyco/blood) and shared by both apps, with AppKit and Win32 windows on top.

## Point, click, mark up

Cards, panels and windows light up as you move. Click to take one, or drag your own area. Most tools have a single-key shortcut, and finished marks stay editable.

<p align="center">
  <img src="docs/media/annotate.gif" width="860" alt="Cards highlight under the pointer. A click selects the window, then a rectangle, an arrow, a text label and two numbered steps are added.">
</p>

## Hide private data in one click

On macOS, choose the mosaic tool and click **Auto redact**. It looks for email addresses, card numbers, IP addresses, API keys, and Chinese phone and ID numbers. The search runs on your Mac. It can miss things, so check the image before you share it.

<p align="center">
  <img src="docs/media/redact.gif" width="860" alt="Auto redact finds an email address, a card number and an IP address in a customer record and covers them with a mosaic.">
</p>

## Make it ready to share

Round the corners, add a watermark, or put the capture on a gradient. The buttons sit beside the selection, and the preview updates as you go.

<p align="center">
  <img src="docs/media/beautify.gif" width="860" alt="The selection gets rounded corners, then a purple, orange and green backdrop.">
</p>

## Copy text that can't be copied

Press <kbd>O</kbd> on a selection, or <kbd>⌥</kbd> <kbd>E</kbd> from anywhere. The original stays on the left and editable text appears on the right. Drag across the image to select the matching lines.

<p align="center">
  <img src="docs/media/ocr.gif" width="860" alt="Text is recognized from a poster. Dragging over three lines in the image selects the same lines in the text.">
</p>

<p align="center"><sub>All four demos show the real macOS interface working on a made-up desktop. The key captions were added for the recording.</sub></p>

## And also

- **Scrolling capture.** Stitch a long page or a wide table, with a live preview and undo. Take over the scrolling by hand at any point.
- **Screen recording.** Save an area as MP4 or GIF and draw while you record. On macOS you can trim the clip and change its speed afterwards.
- **Pinned images.** Keep a reference on top of other windows.
- **Translation.** Translate captured text, or see the translation in place on macOS.
- **Shelf and collage.** Collect recent captures and combine up to 16 into one image.

## Install

Download the latest build from [Releases](https://github.com/margbug01/BloodSnap/releases/latest).

| | Requires | First launch |
| --- | --- | --- |
| **macOS** | macOS 14.4 or later, Apple Silicon | Move BloodSnap to Applications and open it. The app is signed but not notarized, so macOS may block it. If so, go to **System Settings → Privacy & Security** and choose **Open Anyway**. Then allow Screen Recording and restart the app. |
| **Windows preview** | Windows 10 22H2 or Windows 11, x64 | Unzip and run `BloodSnap.exe`. The build is unsigned, so SmartScreen may show a warning. |

Automatic scrolling and selected-text actions on macOS also need Accessibility permission.

The macOS app is available in English, Simplified Chinese and Traditional Chinese. **The Windows preview is still mostly in Chinese** and has fewer features. It does not yet have auto redact, in-place translation, clip trimming or saved capture history.

## Shortcuts

| Action | macOS | Windows |
| --- | --- | --- |
| Capture area | <kbd>⌥</kbd> <kbd>A</kbd> | <kbd>Alt</kbd> <kbd>A</kbd> |
| Capture full screen | <kbd>⌥</kbd> <kbd>⇧</kbd> <kbd>A</kbd> | <kbd>Alt</kbd> <kbd>Shift</kbd> <kbd>A</kbd> |
| Capture after a delay | <kbd>⌥</kbd> <kbd>W</kbd> | <kbd>Alt</kbd> <kbd>W</kbd> |
| Scrolling capture | <kbd>⌥</kbd> <kbd>F</kbd> | <kbd>Alt</kbd> <kbd>F</kbd> |
| Recognize text | <kbd>⌥</kbd> <kbd>E</kbd> | <kbd>Alt</kbd> <kbd>E</kbd> |
| Translate a capture | <kbd>⌥</kbd> <kbd>D</kbd> | <kbd>Alt</kbd> <kbd>D</kbd> |
| Pin the clipboard | <kbd>⌥</kbd> <kbd>P</kbd> | <kbd>Alt</kbd> <kbd>P</kbd> |
| Record MP4 | <kbd>⌥</kbd> <kbd>R</kbd> | <kbd>Alt</kbd> <kbd>R</kbd> |
| Open the shelf | <kbd>⌥</kbd> <kbd>Q</kbd> | <kbd>Alt</kbd> <kbd>Q</kbd> |

Change any of these in **Settings → Shortcuts**.

While editing a capture:

| Key | Tool | Key | Tool |
| --- | --- | --- | --- |
| <kbd>R</kbd> | Rectangle | <kbd>M</kbd> | Mosaic |
| <kbd>A</kbd> | Arrow | <kbd>O</kbd> | Extract text |
| <kbd>W</kbd> | Text | <kbd>P</kbd> | Pin to screen |
| <kbd>D</kbd> | Pen | <kbd>S</kbd> | Save |
| <kbd>N</kbd> | Numbered steps | <kbd>Enter</kbd> | Copy |

## What leaves your computer

- **Text recognition stays local.** macOS uses Vision and Windows uses Windows OCR.
- **Translation depends on the service you choose.** On macOS, the default is Apple Translation. It runs on your Mac, needs macOS 15 or later, and may download a language pack first. If you set up an OpenAI-compatible service, the text goes to the address you entered. On macOS, formula recognition can also send the selected image to your model, and it asks first.
- **History and audio are off by default.** On macOS, saved captures are stored on your disk and are not encrypted. Microphone and system audio are separate switches.

## Build from source

For macOS, install [Blood](https://github.com/anomalyco/blood) 0.0.25 and Xcode with the macOS 26 SDK. This builds the app and installs it to `/Applications`:

```bash
git clone https://github.com/margbug01/BloodSnap.git
cd BloodSnap
bash scripts/install.sh --rebuild
```

For Windows, `scripts/bundle-windows.sh` builds the x64 package with MinGW-w64, on macOS or in MSYS2.

[docs/architecture.md](docs/architecture.md) explains how the code is organized. Test results and known gaps are recorded in [CHECKS.md](CHECKS.md) and [CHECKS-WINDOWS.md](CHECKS-WINDOWS.md), both in Chinese.

## License

BloodSnap is a Blood rewrite based on [MSnip](https://github.com/xy-tuoren/MSnip) and keeps its license, [PolyForm Noncommercial 1.0.0](LICENSE). The source is public, and you may use, change and share it for noncommercial purposes. Keep the license and its `Required Notice` line when you pass it on. Commercial use is not covered.
