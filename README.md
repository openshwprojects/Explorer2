# Explorer2

[![Build & Release](https://github.com/openshwprojects/Explorer2/actions/workflows/build.yml/badge.svg)](https://github.com/openshwprojects/Explorer2/actions/workflows/build.yml)
[![Latest Release](https://img.shields.io/github/v/release/openshwprojects/Explorer2?label=release)](https://github.com/openshwprojects/Explorer2/releases/latest)

A native file manager for Windows, written in C++20 on plain Win32, Direct2D and DirectWrite.

Explorer2 has no third-party library dependencies. The file views, the previewers and every
file-format reader live in this repository and build into a single `Explorer2.exe`.
The interface is available in Polish and English: the first start follows the system's language, and the
Settings tab switches it.

Pre-built Windows x64 binaries (Setup installer, standalone `.exe`, portable `.zip` and
`SHA256SUMS.txt`) are built automatically by GitHub Actions on every push and published on the
[Releases](https://github.com/openshwprojects/Explorer2/releases) page.

## Features

**Browsing**

- Details, list and five icon-size views, with sorting and grouping
- Disk-usage views: a squarified treemap and a sunburst chart
- Dual-pane split view, navigation tree with pinned Quick Access folders, breadcrumb bar
- Light and dark theme (the moon button at the right end of the tab strip)
- Search with filters for date, size, file type and file content
- Network folders: mapped drives and `\\server\share` paths, and `\\server` alone lists its shared folders (also
  from the LAN scanner). A server that does not answer never freezes the window: it is asked in the background,
  and the folder opens by itself when it answers
- Subversion and git repositories by their URL, read-only, like folders (see [Things to know](#things-to-know))
- In-window image and media viewer with a filmstrip. A click on the left or right part of a picture shows the
  previous or next file (an arrow shows where; dragging still pans). For video and audio the mouse wheel moves through the file
  and the transport bar has a volume slider. Pictures, and video and audio, can each be set to open in the
  system's default program instead (Settings tab); Space still shows the built-in viewer
- The player uses the decoders Windows brings: MP4, MOV/QuickTime, M4V, 3GP, MKV, WebM, AVI, DivX, WMV, M2TS, and
  Flash Video (`.flv`) with H.264 video. A file it cannot play (HEVC, AV1, MPEG-2 or 10-bit H.264 inside,
  Flash Video with Sorenson or VP6 video) is not shown as an empty player: a card says why and offers to open it
  in the default program
- With [ffmpeg](https://ffmpeg.org) installed (`ffmpeg.exe` in PATH or next to `Explorer2.exe`; it is not part of
  Explorer2) those files play too, and so do RealMedia (`.rm`, `.rmvb`), MXF, Ogg video, MPEG (`.mpg`, `.vob`), WTV and
  DV. Explorer2 has ffmpeg make an MP4 copy in the temporary folder, plays that, and deletes it when it closes; the
  original is only read. The viewer starts this by itself, the preview pane offers a button. H.264 video is only
  repacked, which takes seconds; anything else is converted (to at most 1920x1080, with the encoder of the graphics
  card when it has one), which takes many minutes for a long film
- The viewer turns a picture by 90° and crops it, and saves the result into the file (or, for a crop, into a copy
  next to it). Photos are shown upright, the way their EXIF orientation says (see [Things to know](#things-to-know))
- A Settings tab with the language, the text size, the theme, how pictures and films open, and which ribbon tabs
  and navigation pane sections are shown - the tool tabs (transfers, hardware, programs, monitoring, LAN, backups,
  log) can be hidden for a plain file manager
- A details view that stays usable in a narrow window or split pane: the columns give up width, the name first,
  and the least needed ones are left out, so the row buttons on the right never end up out of reach

**Preview pane**

- Text and source code with syntax highlighting, and a hex view
- Images, 3D models, PCB and schematic files, spreadsheets, documents, PDF and DjVu
- Archives open like folders (ZIP, TAR, RAR and more) and can be extracted in the background
- Previews are read on a background thread: a large PDF, archive or document, a file inside an
  archive or on an FTP server never holds the window up while it loads

**Tools**

- Transfer queue for copy, move and delete: pause and resume, resuming interrupted copies, speed
  limit, conflict policies and checksum verification
- Own delete engine and File Lock Inspector ("Unlocker"): handles long paths, read-only items and
  names Explorer cannot remove, never follows junctions or symlinks, and lists every item it could
  not delete so it can be retried. When a file or folder is locked during delete, move or inline
  rename, the lock inspector identifies holding processes across open kernel handles, memory-mapped
  sections / loaded DLLs, directory-change watchers, working directories and Windows services, and
  supports non-destructive remote handle closing (with double TOCTOU object verification and
  protected-process guards), service stop, reboot-deferred deletion and UAC-elevated unlocking.
  A Recycle Bin delete never turns into a permanent one: an item the bin cannot take is reported
  and left in place
- FTP and FTPS client with bookmarks and dual-pane transfers
- Backups: scheduled incremental folder sync, or cloud targets through rclone
- Hardware inventory and live telemetry: CPU, GPU, RAM, disks and SMART, network, thermal,
  USB and COM ports
- Long-term system monitoring, recorded by an optional background process
- Installed programs list, LAN scanner, Git and Subversion panel and an operation log
- A Clipboard tab ("Schowek"): what was copied while Explorer2 runs - texts, lists of files and pictures - to put
  back on the clipboard, pin, or save into the open folder as a file (see [Things to know](#things-to-know))

## File formats

Common image formats are decoded through pure-C++ decoders and the Windows Imaging Component. Everything else is read by
code in [`src/formats/`](src/formats), strictly one file format per header across semantic domain folders (`images`, `raw`,
`3d`, `cad`, `archives`, `eda`, `waveforms`, `docs`, `data`, `gis`, `audio`, `security`, `ai`, and shared `common` helpers).
A sample of what is covered:

| Area | Examples |
| --- | --- |
| Images & RAW | PNG, TGA, PSD/PSB, XCF, OpenEXR, DDS, KTX/KTX2, ASTC, WebP, AVIF, HEIC, JPEG XL, Clip Studio `.clip`, Procreate, Affinity, Alias PIX, Utah RLE, MIFF, Khoros VIFF, Amiga `.info`, Atari DEGAS, C64 Koala, ZX Spectrum `.scr`, Xbox `.xpr`, Godot `.stex`/`.ctex`, Doom 3 `.bimage`, X11 `.xwd`, TTF/OTF/TTC/WOFF/WOFF2, CR3/NEF/ARW/RAF/RW2/DNG |
| 3D models & CAD | OBJ, STL, PLY, 3DS, FBX, GLB/glTF, USD/USDC/USDZ, COLLADA, Blender, Cinema 4D, ZBrush `.ztl`/`.zpr`, Granny2 `.gr2`, STEP/IGES, Parasolid `.x_t`/`.x_b`, ACIS `.sat`/`.sab`, SolidWorks, Inventor, Solid Edge, SpaceClaim, DWG/DXF, Autodesk DWF/DWFx, CLI slices, Abaqus `.inp`, ANSYS `.cdb`/`.cas`, Nastran `.nas`, X-Plane `.obj8`, Minecraft/Minetest schematics, PS1 `.tmd`, Westwood `.w3d`, Halo `.jms` |
| Electronics & Waveforms | KiCad, Eagle (`.brd`/`.sch`/`.dru`), Altium, OrCAD (`.dsn`/`.olb`), QSPICE `.qsch`, Gerber/ODB++/IPC-2581, Microwind `.msk`, GDSII/OASIS, LEF/DEF, ISPD Bookshelf, Liberty `.lib`, Berkeley `.eqn`/`.pla`, Jam `.jbc`, Xilinx/Lattice/Altera bitstreams, VCD/FST/LXT2/VZT, Yokogawa `.wvf`, DSLogic `.dsl`, Sigrok `.sr`, Rigol/LeCroy/Tektronix scopes, Touchstone `.s1p`–`.s8p`, SigMF |
| Documents, Data & Security | CSV, XLSX, ODS, DOCX, ODT, RTF, PPTX, ODP, Visio `.vsdx`, Apple iWork, EPUB, FB2, PDF, DjVu, SQLite, Parquet, Arrow/Feather, Avro, HDF5, NetCDF, SAS/SPSS/Stata, Amazon Ion, UBJSON, Mozilla `.jsonlz4`, Quicken `.qif`, OFX/QFX, Mapbox `.mvt`, WKT/WKB, Core Audio `.caf`, WavPack `.wv`, Monkey's Audio `.ape`, True Audio `.tta`, DSD `.dsf`, AMR `.amr`/`.awb`, SPC/VGM/VGZ/NSF/SID, subtitles and lyrics (SRT, ASS, WebVTT, TTML/DFXP, SAMI, YouTube `.sbv`, `.lrc`), Windows `.evtx`/Registry/Jump Lists, Safari `.binarycookies`, PKCS#12/JKS/X.509 |
| Archives & Filesystems | ZIP/ZIP64 (Deflate, Deflate64, BZip2, LZMA, PPMd, Zstd, XZ), TAR (plain or packed as `.gz`, `.bz2`, `.xz`, `.zst`, `.lz4`, `.lz`, `.lzma`), 7z (LZMA/LZMA2/PPMd/BCJ2), RAR 2.x to RAR5, CAB (Stored/MSZIP/LZX), DMG (Zlib/BZ2/LZFSE/LZMA), WIM, ISO9660/UDF, FAT12/16/32, exFAT, NTFS, ext2/3/4, HFS+, SquashFS, ROMFS, CramFS, QCOW2/VMDK/VDI/VHDX, ALZ, ZOO, ARC, StuffIt `.sit` |
| Game archives | PK3 / PK4 / IWD, Quake/SiN PAK, GTA IMG, Silkroad PK2, Valve VPK & Steam GCF, Blizzard MPQ, Bethesda BSA/BA2, Nintendo SARC/SZS & NARC, BioWare ERF/RIM/KEY+BIF, Doom/Quake/Half-Life WAD, Ensemble BAR/DRS, Heroes III LOD |

Depth varies. The common formats get a full viewer, while many of the rarer ones are inspectors
that show a file's header, structure and metadata rather than rendering it.

## Building

Requirements: Windows 10 or 11 (x64) and Visual Studio 2022, or its Build Tools, with the
"Desktop development with C++" workload. The workload includes the Windows SDK.

```bat
build.bat
```

The script locates Visual Studio through `vswhere`, stamps version metadata from `VERSION` and Git
into `build/version_gen.h`, compiles everything in `src/` and writes `Explorer2.exe` to the
repository root. Intermediate files go to `build/`.

To also package the Windows Setup installer (`Explorer2-Setup-<ver>-x64.exe`, requires
[Inno Setup 6](https://jrsoftware.org/isinfo.php)), standalone versioned `.exe`, portable `.zip`
and `SHA256SUMS.txt` into `dist/`:

```bat
build_installer.bat
```

### File readers on Linux

Explorer2 itself runs only on Windows, but its file readers (images, 3D models, boards, documents,
archives) also build on Linux, without the window, as a command-line program. The Windows calls
they make are supplied by `src/PlatformCompat.h`. It is a second compiler's check of the readers,
and it lets them be fuzzed with the sanitizers. It needs a C++20 compiler and CMake 3.13 or newer
(tested with GCC 9.4 and CMake 3.16 on Ubuntu 20.04):

```sh
cmake -S linux -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
build-linux/explorer2-readers testdata/*
```

`explorer2-readers FILE...` prints what each reader made of each file. `explorer2-readers
--inspect-files <list> <result>` works like the option of the same name in `Explorer2.exe`, so
`python3 tools/fuzz_samples.py` drives it (on Linux, `build-linux/explorer2-readers` is the default
`--exe`). Configure with `-DEXPLORER2_SANITIZE=ON` to build with AddressSanitizer and
UndefinedBehaviorSanitizer; expect that build to be slow (with GCC 9 the largest reader files take
over an hour each). A crash is reported with the module and offset, and with
`-DCMAKE_BUILD_TYPE=RelWithDebInfo`, `addr2line -e build-linux/explorer2-readers 0x<offset>`
turns that into a source line.

Most formats are decoded by Explorer2's own code, and the Linux build reads every sample in
`testdata/` that the Windows build reads, except the ones that need what is listed here. What
Windows itself decodes is left out on Linux, and those files are turned down:

- JPEG data inside other formats where WIC is used (DICOM images with JPEG-compressed pixels,
  embedded JPEG / JPEG 2000 streams), and lossy/inter AVIF and HEIF items that Explorer2's pure-C++
  intra decoders hand off to Media Foundation / WIC
- EMF / WMF metafiles (GDI)
- Windows 10 compressed Prefetch files (the decompressor is in `ntdll.dll`)
- Encrypted or multi-volume RAR and 7z files, RAR 1.5, and exotic 7z codecs, which need 7-Zip or UnRAR
  (ZIP/ZIP64, CAB, RAR 2.x to RAR5, 7z LZMA/LZMA2/PPMd/BCJ2, DMG LZFSE/LZMA/Zlib/BZip2, WOFF2/Brotli and PNG
  unpack natively in pure C++).

Certificates are shown as their ASN.1 structure instead of CryptoAPI's decoded fields. Legacy
8-bit text that Windows decodes with the system code page is decoded as Windows-1252.

## Running

```bat
Explorer2.exe [folder]
```

| Option | Purpose |
| --- | --- |
| `--version <file>` | Write the application version and PE file version to `<file>` and exit |
| `--self-test <stage> [report]` | Run the built-in tests and exit (see [Self-tests](#self-tests)) |
| `--dump-hw <file>` | Write a hardware, SMART and thermal diagnostics dump to a file and exit |
| `--inspect-files <list> <result>` | Run the file readers on every file named in a list and record what each did (used by `tools/fuzz_samples.py`) |
| `--monitor-daemon` | Run the background monitoring recorder. The app starts it when monitoring is enabled |

To check the layout for high-DPI displays on a 100% one, set the environment variable
`EXPLORER2_FORCE_DPI` (for example `144`, which is 150% scaling) before starting Explorer2.
`EXPLORER2_UPDATE_TEST_VERSION` (for example `1.0.1`) makes a build pose as that version for the
update check, which a build made from source otherwise skips.

Settings, FTP bookmarks, backup jobs, monitoring data and logs are stored under
`%LOCALAPPDATA%\Explorer2`.

Every session writes a log to `%LOCALAPPDATA%\Explorer2\Logs` (the Log tab shows the current
one; logs older than 30 days and all but the newest 40 are removed). Should the program ever
stop with an error, the last lines of that session's log say where: the exception code and the
call stack, each entry as `module+offset`. A file reader that gives up on a damaged file leaves
a `[Reader]` line there as well.

### Optional tools

Explorer2 uses these when they are installed, and works without them:

- **git**: the Git panel, and browsing git repositories by URL
- **A command-line Subversion client** (`svn.exe`: TortoiseSVN installed with its "command line client tools",
  SlikSVN, or another build on the PATH): the panel for Subversion working copies, and browsing Subversion
  repositories by URL. The panel only reads a working copy: the changes, the history, a revision's changed
  paths, a summary of the local diff, and what the repository has that the working copy has not. svn and git
  run without prompts, so a server that needs a password the client has not stored is reported as an error.
- **rclone**: cloud backup targets
- **7-Zip or WinRAR** (default install location): extracting encrypted or multi-volume RAR and 7z archives. The
  "ZIP" button and "Wyślij do" / "Send to" > "Folder skompresowany (zip)" use 7-Zip when it is installed and
  Windows' own compressed folders otherwise (on Linux they need `7z`); "Wyodrębnij" / "Extract" without 7-Zip
  unpacks with Explorer2's own reader.
- **UDisks2** (Linux; `udisksctl`, part of every desktop, with `gdbus` or `busctl` for the attribute table): SMART
  data of SATA and NVMe drives without root rights, and mounting a USB stick or card from the drive list.
  NVMe health data needs UDisks2 2.10 or newer. **smartmontools** (`smartctl`) is used as well when Explorer2
  may open the disk itself (run as root); `gio` can do the mounting when `udisksctl` is missing.
- **jpegtran** (Linux; libjpeg-turbo's command-line tool): turning a JPEG without compressing it again

### Things to know

- The Settings tab has a "UI scale" setting with "Larger text" and "Smaller text" buttons (also Ctrl and +, Ctrl
  and -, Ctrl and 0) that makes the whole interface larger or smaller without changing the display scaling of
  Windows or of the Linux desktop. The Linux build has it too: its software renderer draws everything at the
  chosen size (text rasterized at that size, not stretched), the address and search boxes included.
- A photo that is stored turned (EXIF orientation: phones store what the sensor saw and note how the phone was
  held) is shown upright in the list, the preview pane and the viewer, with its sides as you see them. Turning,
  cropping and resizing work on that upright picture and write a file that needs no turning.
- "↻ 90°" and "↺ 90°" in the viewer (and "Rotate" in the context menu) save the turned picture into the file. A
  JPEG whose sides are both multiples of 16 pixels - which is what cameras and phones produce - is turned without
  being compressed again, so nothing is lost however often it is turned; any other JPEG, and every crop, is
  compressed again at a quality at which that does not show. A JPEG keeps its EXIF data (date, camera, GPS) and
  colour profile, and on Windows its other metadata too; the small preview picture inside the EXIF data is
  dropped, because it would keep showing the old picture. On Linux the turn without loss is done by `jpegtran`
  (libjpeg-turbo's tool, package `libjpeg-turbo-progs` or `libjpeg-turbo-utils`) when it is installed; without it
  the JPEG is compressed again. PNG, GIF and BMP keep their pixel format on Windows (a palette PNG stays one). A
  format Explorer2 cannot write (WebP, RAW, HEIC; on Linux also GIF and TIFF) is not turned or cropped in place.
- "Przytnij" / "Crop" in the viewer puts a frame on the picture: drag its corners and edges, its middle to move
  it, or outside it to draw a new one. "Save" (Enter) replaces the file with the cropped picture, "Save a copy"
  writes `name_crop.jpg` next to it (for WebP, RAW and HEIC a JPEG or PNG copy), Esc gives the frame up.
- The Clipboard tab keeps up to 60 entries, 12 of them pictures, in memory only: nothing is written to disk and
  the list is gone when Explorer2 closes; pinned entries stay when the history is cleared or full. What a password
  manager marks as private is not kept (on Windows the `ExcludeClipboardContentFromMonitorProcessing` and
  `CanIncludeInClipboardHistory` formats, on Linux KeePassXC's and KDE's `x-kde-passwordManagerHint`), and "Keep a
  clipboard history" on the tab switches the history off. "Paste as a file" saves a text as a UTF-8 `.txt` and a
  picture as a `.png` in the open folder. On Linux the clipboard is looked at once a second, so something copied
  and replaced again within that second can be missed.
- "Open with" in the context menu lists the programs Windows recommends for the file's type - the list Windows
  Explorer shows, Store apps such as "Movies & TV" included - and opens the selected files of that type with the
  one you pick. Windows takes a moment to answer, so the list is asked for when the submenu opens and kept for a
  few minutes per type. On Linux it is a fixed list of common editors and viewers.
- An `.img` file opens like a folder when it is a GTA archive (San Andreas' `VER2`, or GTA III / Vice City's
  `.img` with its `.dir` next to it) or a disk image Explorer2 can read; any other `.img` opens as a file.
- "Pictures in the default program" and "Video/audio in the default program" on the Settings tab decide what a
  double-click or Enter does with such files: the built-in viewer, which takes the place of the file list, or the
  program the system opens them with. Space and the context menu show the built-in viewer either way.
- "Ribbon tabs" on the Settings tab hides tabs you do not use; File, Home and Settings always stay. A hidden tab
  comes back while it is in use (a shortcut opened it, or files are being copied) and goes again afterwards.
- "Navigation pane sections" on the Settings tab chooses what the tree on the left shows: Quick access, Dropbox and
  OneDrive, the Recycle Bin and the FTP servers can each be switched off; the drives are always there. Pinning a
  folder brings a hidden Quick access section back.
- "Win+E opens Explorer2" on the Settings tab gives that shortcut to Explorer2 for the current user. It writes one key
  under `HKEY_CURRENT_USER\Software\Classes\CLSID\{52205fd8-5dfb-447d-801a-d0b52f2e83e1}` and removes it when
  switched off; nothing else in the system is changed and no administrator rights are needed. Switch it off before
  deleting a portable copy (the uninstaller of the Setup version does that itself; a copy that was only moved is
  found again the next time it starts).
- Once a day Explorer2 asks GitHub for the tag of the newest release
  (`api.github.com/repos/openshwprojects/Explorer2/releases/latest`) and shows a note in the status bar when it
  is newer than the running version. Nothing else is sent, nothing is downloaded or installed, and the check can
  be switched off on the Settings tab. The version number in the status bar opens the releases page.
- A USB stick or card that is plugged in or removed shows up in the drive list by itself; a drive letter made in
  another way (`subst`, `net use`) appears when you come back to the window or press F5. On Linux a mounted
  drive appears by itself, and a stick or card that is plugged in but not mounted is listed as "not mounted":
  opening it mounts it (through UDisks2, as the desktop's own file manager does) and shows its folder. Fixed
  disks that are not mounted are not listed.
- Files dragged out of the window can be dropped on other programs (a browser upload, a chat window,
  Windows Explorer, the desktop, an Android emulator kept on top of Explorer2). The program you drop them on
  decides whether they are copied or moved. Win+D or Alt+Tab with the button still held keeps the drag going,
  so the files can still be dropped on the desktop or the window you switched to.
- "Wyślij do" / "Send to" lists everything in Windows' SendTo folder ("Adresat poczty", "Dokumenty", Bluetooth,
  shortcuts to programs) and hands all the selected items to the entry, as Windows Explorer does. "E-mail" on
  the Share tab attaches the files through the mail program (one that supports MAPI: Outlook, Thunderbird...);
  with none, for example only Windows' own Mail app, it opens a new message that lists their paths.
- Dragging with the right mouse button ends in a menu: "Kopiuj tutaj" / "Copy here", "Przenieś tutaj" /
  "Move here", "Utwórz skróty tutaj" / "Create shortcuts here" (Windows only) or "Anuluj" / "Cancel"; the one in
  bold is what a left-button drag would do. Dropped on another program, that program shows its own menu. A
  right click that does not move opens the item's menu when the button is let go, as in Windows Explorer.
- Delete moves items to the Recycle Bin and Shift+Delete removes them for good. Neither asks for
  confirmation unless you switch that on in the Delete button's menu.
- Ctrl+Z after a Recycle Bin delete works from hidden copies (hard links, so they take no extra
  space) that Explorer2 keeps in `.explorer2_undo` at the root of the drive while it runs. They
  are removed when it exits; what a crashed session leaves behind is removed at the next start.
  A deleted folder comes back out of the Recycle Bin itself.
- On Linux, Delete uses the desktop's trash as GNOME and KDE do: the home trash for the home folder's
  drive, and on a USB stick or another partition that drive's own `.Trash-<uid>` folder, so nothing is
  copied between drives. The Recycle Bin view shows and restores the items of every drive. Drives kept in
  memory (tmpfs), system and network drives have no trash: Explorer2 asks before deleting there for good.
- Extracting an archive never replaces a file that is already there. From ZIP and TAR archives
  the new file is saved next to it as `name (2)`; where 7-Zip, UnRAR or tar does the unpacking,
  that file is skipped. Entries that point outside the destination folder are never written.
- FTP bookmarks are saved as URLs in `ftp_bookmarks.ini`. A password that is part of the URL is
  stored there in plain text.
- A Subversion or git repository URL typed in the address bar opens like a folder: `svn://`,
  `svn+ssh://`, `git://`, `ssh://`, or `http(s)://` and `file://` addresses that answer as a repository.
  GitHub and GitLab links to a folder (`.../tree/<branch>/<path>`, also with a `/` in the branch name)
  open that branch at that folder, and the panel of a working copy or a git repository has a link to
  its repository on the server. It is read-only: files open, preview and copy out as copies in
  `%TEMP%\Explorer2_RepoFiles`; folders cannot be copied out. For git, the first visit makes a shallow
  clone with the folder structure only (`%TEMP%\Explorer2_Repos`) and each file is downloaded when it
  is opened, so sizes are not shown. Use `ssh://git@host/path` for addresses written as `git@host:path`.
- If FileZilla is installed, the sites in its Site Manager appear in Explorer2's FTP list
  automatically.
- Monitoring is off by default. When enabled it records one CSV row per interval and can start
  with Windows, either from the per-user Run key or, for SMART access, as an elevated scheduled
  task named `Explorer2Monitor`.

## Self-tests

The test suite is built into the executable:

```bat
Explorer2.exe --self-test all build\selftest_report.txt
```

Explorer2 is a GUI program, so nothing is printed to the console. Read the report file and check
the exit code, which is 0 when every test passed. If a test takes the program down, the report says
that the run did not finish and `<report>.crash.txt` names the place. From PowerShell:

```powershell
$p = Start-Process .\Explorer2.exe -ArgumentList '--self-test','all','build\selftest_report.txt' -Wait -PassThru
$p.ExitCode
```

`<stage>` is `all`, a stage number (`1` to `10`, `12`, `13`, `14`, `15` or `16`), `vcs` for the Git and
Subversion panel's back end alone, or `100x`, which repeats stages 1 to 10 a hundred times.

The tests read sample files from `testdata/`, which must sit next to the executable or in the
current directory. The release packages do not include it: to run every test, start the self-test with a
copy of the repository as the current directory. Without it, every test that reads a sample file fails, and
the report starts with a `[NOTE]` that says so. Some of them exercise the real machine: they ping 127.0.0.1,
scan the loopback addresses 127.0.0.1 - 127.0.0.6 the way the LAN tab scans a network (Windows), ask `\\localhost` for
its shared folders, try to reach `\\10.255.255.1` (a host that never answers) in the background, enumerate USB
controllers, render a PDF through Windows, start a second copy of the executable to check that
it ends cleanly, move one small file and one small folder to the Recycle Bin and take them out again, write and remove a
scratch key under `HKEY_CURRENT_USER\Software\Explorer2SelfTest`, and briefly use
the hidden undo folder on the drive that holds `%TEMP%`. When git is installed, they create a small
local git repository and browse it by its `file://` URL; when a Subversion client with `svnadmin.exe`
is installed, they do the same with a Subversion repository and test the Subversion panel against a
working copy of it. Everything else they write goes to `%TEMP%\Explorer2_SelfTest` and is removed.

`python tools/fuzz_samples.py` is a second, slower check: it makes thousands of damaged copies
of the samples and has every file reader read them. A reader has to cope with a damaged file or
turn it down; a crash, an escaped exception or a reader that never returns is reported together
with the file that caused it.

Three tests need private files: two large archives and an FBX model. They are skipped unless you point
them at your own files:

| Variable | Value |
| --- | --- |
| `EXPLORER2_TEST_RAR5` | Path to a large RAR5 archive |
| `EXPLORER2_TEST_RAR5_FILES` | Optional: the number of files that archive must list |
| `EXPLORER2_TEST_IMAGE_RAR` | Path to an archive whose first image is a PNG |
| `EXPLORER2_TEST_FBX` | Path to an FBX model |
| `EXPLORER2_TEST_FBX_COUNTS` | Optional: `vertices,triangles` that model must come out with |

## Repository layout

| Path | Contents |
| --- | --- |
| `src/` | Application sources |
| `src/formats/` | File-format readers, one header per format family |
| `linux/` | The readers' Linux build (see [File readers on Linux](#file-readers-on-linux)) |
| `res/` | Application icon |
| `installer/` | Inno Setup 6 Windows x64 installer definition (`Explorer2.iss`) |
| `testdata/` | Sample files for the self-tests, with their sources and licences |
| `tools/` | Scripts: `gen_version.ps1` generates version headers, `make_samples.py` regenerates the self-made samples, `fuzz_samples.py` is the damaged-file test |
| `VERSION` | Base semantic version (`MAJOR.MINOR.PATCH`) |
| `build.bat` | Build script |
| `build_installer.bat` | Builds `Explorer2.exe`, Setup installer, portable ZIP and `SHA256SUMS.txt` into `dist/` |

## License

Explorer2 is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation, either version 3 of
the License, or (at your option) any later version. It comes with no warranty. The full text
is in [LICENSE](LICENSE).

Copyright (C) 2026 the Explorer2 authors.

Some sample files in `testdata/` come from other projects and keep their own licences. They
are listed, with authors and licence texts, in [testdata/README.md](testdata/README.md). One of
them, `testdata/quake2_ratamahatta.md2`, is not covered by the GPL: its author does not allow it
to be distributed as part of a commercial product, so remove it before any commercial
redistribution.
