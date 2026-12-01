<div align="center">
  <img src="docs/media/logo.png" alt="HosEW Pilot Logo" width="144" height="144" />
  <h1>HosEW Pilot</h1>
  <p><strong>A blazing-fast native C++20 &amp; Direct2D 1.1 file manager for Windows — built for instant speed, full native Arabic/RTL text, live video inspection, and zero-lag productivity.</strong></p>

  <p>
    <a href="https://github.com/hossam201695/HosEWPilot/releases/latest">
      <img src="https://img.shields.io/badge/Download-v1.0.0%20Portable%20(1.3%20MB)-0ea5e9?style=for-the-badge&logo=windows" alt="Download v1.0.0" />
    </a>
    <img src="https://img.shields.io/badge/C%2B%2B20-Direct3D%2011%20%2B%20Direct2D%201.1-f59e0b?style=for-the-badge" alt="C++20 Direct2D" />
    <img src="https://img.shields.io/badge/Arabic%20%2F%20RTL-100%25%20Native%20DirectWrite-10b981?style=for-the-badge" alt="Arabic RTL Native" />
    <img src="https://img.shields.io/badge/License-MIT-8b5cf6?style=for-the-badge" alt="MIT License" />
  </p>

  <p>
    <a href="#live-demos">Live Demos</a> •
    <a href="#what-issues-it-solves">Problems Solved</a> •
    <a href="#why-make-hosew-pilot-your-main-file-explorer">Why Switch?</a> •
    <a href="#top-features">Top Features</a> •
    <a href="#screenshots">Screenshots</a> •
    <a href="#keyboard-shortcuts">Shortcuts</a> •
    <a href="#building-from-source">Build</a>
  </p>
</div>

---

## Live Demos

### Smooth `Ctrl + Mouse Wheel` Zoom & Floating HUD Controls
Seamlessly glide from **Details** → **List** → **Grid (S / M / L / XL Icons)** with hardware-accelerated thumbnails, bilingual Arabic & English names, bottom-left live filter pill, and bottom-right zoom controls.

<p align="center">
  <img src="docs/media/demo_hero.gif" alt="HosEW Pilot smooth Ctrl+Wheel zoom across Details, List, and Grid views" width="900" />
</p>

### Full-Bleed Multi-Mode Inspector & Live Video Player (`Space`)
Preview portrait reels, 4K images, documents, code, **Hex**, **Info**, and **SHA-256 / MD5 hashes** right inside the Inspector — plus real-time hardware-decoded video playback with a draggable scrub timeline and cinema expand (`⤢`).

<p align="center">
  <img src="docs/media/demo_inspector.gif" alt="HosEW Pilot Full-Bleed Inspector with live video playback, Info, Hex, Hash, and Cinema Expand" width="900" />
</p>

### Zero-Flicker Animated Tabs & 5 Live Drive/Folder Icon Styles
Open and switch tabs with zero blank flicker and buttery 125 Hz tab animations, then switch between **Windows Original**, **Modern 3D**, **Minimalist Flat**, **Neon Glass**, and **Retro Classic** drive icons on the fly.

<p align="center">
  <img src="docs/media/demo_tabs_and_styles.gif" alt="HosEW Pilot zero-flicker tabs and live icon style switching" width="900" />
</p>

---

## What Issues It Solves

| Legacy / Existing Tool | Pain Point | How **HosEW Pilot** Fixes It |
| :--- | :--- | :--- |
| **Voidstar FilePilot** | Renders Arabic & non-ASCII filenames as **`???????`** (no proper Unicode/BiDi fallback or Arabic diacritic-normalized filtering). | End-to-end UTF-16 Win32 APIs (`FindFirstFileExW`, `CreateFileW`, long-path `\\?\` support) paired with **DirectWrite BiDi/RTL shaping** and Arabic-normalized search (`أ/إ/آ → ا`, `ة → ه`, `ى → ي`, ignoring tashkeel). |
| **Windows 11 File Explorer** | `150–400 ms` UI stalls opening tabs, slow folder switching, no recursive folder sizes, weak preview pane, no built-in hex/hash/treemap/diff tools. | Asynchronous multi-pool architecture loads directories in **`0.3–0.4 ms`**, persists folder sizes across launches, plays MP4/HEVC reels inline, and includes a full power-tool suite in a **single portable EXE**. |
| **Electron / WebView File Managers** | Heavy **200–400+ MB RAM**, multi-second cold startup, and sluggish scrolling on media-heavy folders. | Pure compiled native **C++20 + Direct3D 11 + Direct2D 1.1** (`~1.3 MB` standalone binary, `0.00%` idle CPU when animations settle, GPU bitmap LRU caching). |
| **Slow Media Thumbnailing & Launching** | Waiting on Explorer shell thumbnail queues, VLC traffic-cone fallbacks on MP4s, and UI freezes when launching heavy apps/videos. | Direct multi-threaded **Windows Media Foundation + WIC (EXIF fast path)** decoder, persistent binary disk caches (`thumbs_v1`, `foldersizes_v1`), and non-blocking detached STA **`ShellExecuteExW`** launches (`0.0 ms` UI return). |

---

## Why Make HosEW Pilot Your Main File Explorer?

1. **Instant Everything — Zero UI Stalls:** Directory enumeration, drive icon extraction (`SHIL_JUMBO` 256×256), media thumbnailing, folder-size walking, file hashing, and file launching run on **isolated priority thread pools** (`Urgent` UI actions never wait behind a background `C:\` size scan).
2. **Event-Driven `0.00%` Idle CPU:** Smooth 125 Hz animations run only while scrolling, zooming, or sliding tabs — once settled, the timer halts cleanly so background battery/CPU usage drops to **0.00%**.
3. **Built for Creative, Video & Bilingual Workflows:** Designed for editors, developers, and Arabic/English Windows users managing thousands of vertical reels, PSDs, project folders, archives, and source trees side by side.
4. **Drop-In Portable Single Executable:** No installer, no `.NET`, no Node.js, no WebView2 bloat — just one self-contained `HosEWPilot.exe` ready to run anywhere on Windows 10 / 11 (x64).

---

## Top Features

### ⚡ Blazing Performance & GPU Rendering Engine
- **Custom Direct3D 11 + Direct2D 1.1 + DirectWrite Renderer:** Razor-sharp Per-Monitor V2 DPI scaling, rounded card shapes, and `HIGH_QUALITY_CUBIC` bitmap resampling.
- **64-Entry RAM Directory LRU Cache + Zero-Flicker Tabs:** Cloning tabs and revisiting folders feels instantaneous (`0.0–0.4 ms`), with deferred `Loading...` states to avoid flashes.
- **Persistent Folder Size & Thumbnail Caches:** Bottom-up post-order subtree walker caches root & descendant folder sizes in one pass with timestamp validation, stale-while-revalidate instant display, and `%LOCALAPPDATA%\HosEWPilot` binary persistence.
- **Instant Async Launching:** Detached STA launcher for files, apps, photos, videos, Terminal, Properties, and Explorer reveal.

### 🌍 First-Class Native Arabic & International Support
- Native RTL/BiDi glyph shaping across file lists, thumbnails, Quick Access sidebar, breadcrumbs, tabs, inline rename, and text previews (UTF-8, UTF-8 BOM, UTF-16 LE/BE, Windows-1256 fallback).
- **Arabic-Normalized Filter & Recursive Search (`/` or `Ctrl+F`):** Matches Arabic text regardless of *hamza* forms, *ta marbuta*, *alef maksura*, or diacritics (`tashkeel`).

### 🎬 Full-Bleed Multi-Mode Inspector & Live Video Playback (`Space`)
- **4 Inspector Modes:** **`Preview`** | **`Info`** | **`Hex`** (8-byte + ASCII inspector) | **`Hash`** (hardware-accelerated CNG **SHA-256** & **MD5**).
- **Real-Time Media Foundation Video Player:** Play/Pause directly inside the Inspector (`~30 fps`), scrub seamlessly along the live timeline, toggle **`Fit / Fill`** crop, or click **`⤢`** for Cinema Expand width.
- Supports **1600px WIC images**, **1280px aperture-cropped H.264/HEVC video**, audio waveform playback (`WinMM`), syntax/Arabic text, and virtual **ZIP** peek.

### 💽 High-Resolution `This PC` & Deep Customization
- **Dedicated `This PC` Details View:** `Name | Type | File System | Free Space | Size | Percent Full` progress bars with instant drive polling.
- **Crisp `This PC` Grid View:** Scales smoothly up to `300 px` with `256×256 SHIL_JUMBO` native Windows drive & BitLocker icons.
- **5 Selectable Drive & Folder Icon Styles:** **Windows Original**, **Modern 3D**, **Minimalist Flat**, **Neon Glass**, and **Retro Classic** — switchable in `Settings → Appearance` (`Ctrl+,`) or live via the top-right `⋮` menu.
- **Custom Themes, Shapes & Storage Bars:** Obsidian Dark, Midnight Blue, and Clean Light themes; **Rounded / Pill / Sharp** cards; **Cyan / Health / Emerald / Violet** storage bars.

### 🛠 Built-In Power-User File Workspace
- **Multi-Pane Splits & Views:** Single, Vertical Split (`Ctrl+Shift+S`), Horizontal Split (`Ctrl+S`), 3-Column (`Ctrl+Alt+3`), and 2×2 Quad (`Ctrl+Alt+4`); **Details**, **Grid**, **Miller Columns**, and **Inline Tree** views.
- **Virtual ZIP Browsing (`Enter` on `.zip`):** Browse inside archives natively and extract single members on double-click, or compress/extract via `Ctrl+Shift+Z`.
- **Zoom-In Path Bar Navigator (`Ctrl+L` / click path bar):** Live directory dropdown with `Tab` autocomplete and `Ctrl+Enter` open in split pane.
- **Power Utilities Included:** **Disk Space Treemap** (`Ctrl+Shift+D`), **SHA-256 Duplicate File Finder** (`Ctrl+Shift+U`), **Side-by-Side Text Diff** (`Ctrl+Shift+E`), **Regex Batch Rename** (`Ctrl+M`), **File Shelf Staging Drawer** (`Alt+S` / `B`), **Multi-Threaded Overlapped Transfer Engine** (`Ctrl+J`), **Undo/Redo** (`Ctrl+Z` / `Ctrl+Y`), **Flatten Subfolders** (`Ctrl+E`), and live **Git Status & Branch Badges**.

---

## Screenshots

<table>
  <tr>
    <td width="50%" align="center">
      <strong>Arabic &amp; English Grid + Live Full-Bleed Inspector</strong><br/>
      <img src="docs/media/shot_arabic_grid_inspector.png" alt="Arabic & English Grid view with Full-Bleed Inspector" />
    </td>
    <td width="50%" align="center">
      <strong>High-Res <code>This PC</code> Grid (256px Windows Original Icons)</strong><br/>
      <img src="docs/media/shot_thispc_grid.png" alt="This PC XL Grid with native 256px Windows drive icons" />
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <strong><code>This PC</code> Details View with Storage Bars</strong><br/>
      <img src="docs/media/shot_thispc_details.png" alt="This PC Details view showing File System, Free Space, Size, and Percent Full" />
    </td>
    <td width="50%" align="center">
      <strong>Interactive Path Bar Navigator (<code>Ctrl+L</code>)</strong><br/>
      <img src="docs/media/shot_path_navigator.png" alt="Interactive Zoom-In Path Navigator with Tab autocomplete" />
    </td>
  </tr>
  <tr>
    <td colspan="2" align="center">
      <strong>Settings → Appearance (5 Icon Styles, 3 Card Shapes &amp; 4 Storage Bar Colors)</strong><br/>
      <img src="docs/media/shot_settings_appearance.png" alt="HosEW Pilot Settings Appearance panel" width="760" />
    </td>
  </tr>
</table>

---

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+Wheel` | Continuous zoom across Details ↔ List ↔ Grid (`S / M / L / XL`) |
| `Space` | Toggle Full-Bleed Quick Look Inspector (Preview / Info / Hex / Hash + Video Player) |
| `Ctrl+L` / `Alt+D` | Open Interactive Path Bar Navigator (`Tab` autocomplete, `Ctrl+Enter` open in split) |
| `/` or `Ctrl+F` | Instant Arabic-normalized filter (`Ctrl+Shift+F` for recursive subfolder search) |
| `Ctrl+1 / 2 / 3 / 4` | Switch between Details, Grid, Miller Columns, and Inline Tree views |
| `Ctrl+T` / `Ctrl+W` / `Ctrl+Tab` | New Tab / Close Tab / Cycle Tabs (also middle-click to close, drag to reorder) |
| `Ctrl+Shift+S` / `Ctrl+S` | Toggle Vertical / Horizontal Split (`Ctrl+Alt+3` / `Ctrl+Alt+4` for 3-Col &amp; 2×2 Quad) |
| `Ctrl+E` | Toggle Flatten Subfolders |
| `Ctrl+B` | Toggle Quick Access Sidebar |
| `F2` / `Ctrl+M` | Inline Rename (stem-selected) / Regex Batch Rename |
| `Ctrl+Shift+D` / `U` / `E` | Disk Space Treemap / Duplicate Finder / Side-by-Side Diff |
| `B` / `Alt+S` / `Ctrl+J` | Add to File Shelf / Toggle Shelf / Toggle Transfer Queue |
| `j k h l` / `gg G` / `yy dd p` | Optional Vim navigation &amp; file operations |
| `Ctrl+,` / `Ctrl+Shift+P` | Open Settings / Command Palette |

---

## Building from Source

**Requirements:** Windows 10/11 (x64) and Visual Studio 2022 / Build Tools with the **Desktop development with C++** workload (`MSVC v143+` &amp; Windows SDK). Zero third-party libraries required.

```bat
git clone https://github.com/hossam201695/HosEWPilot.git
cd HosEWPilot
build.bat
```

`build.bat` automatically locates `vcvars64.bat` via `vswhere.exe` and compiles a standalone static (`/MT /O2 /GL /LTCG`) binary at `build\HosEWPilot.exe` (`0` warnings at `/W4`).

---

## License

Released under the [MIT License](LICENSE).
