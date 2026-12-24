@echo off
setlocal
cd /d "%~dp0"

rem Find the MSVC x64 toolchain. Nothing to do inside an x64 developer prompt; otherwise ask vswhere
rem for the newest Visual Studio (any edition, Build Tools included) that has the C++ tools.
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto toolchain_ready
set "VSINSTALL="
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "VSINSTALL=%%i"
if not defined VSINSTALL set "VSINSTALL=%ProgramFiles%\Microsoft Visual Studio\2022\Community"
if not exist "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" goto no_toolchain
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
:toolchain_ready

if not exist build mkdir build
if not "%E2_SKIP_GEN_VERSION%"=="1" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\gen_version.ps1" >nul 2>&1
)
set "E2_VER_RC="
set "E2_VER_CL="
if exist build\version_gen.h (
    set "E2_VER_RC=/i build /i src /d E2_HAS_GENERATED_VERSION"
    set "E2_VER_CL=/Ibuild /DE2_HAS_GENERATED_VERSION"
) else (
    set "E2_VER_RC=/i src"
)
del /Q build\Explorer2.running*.bak >nul 2>&1
if exist Explorer2.exe move /Y Explorer2.exe build\Explorer2.running.%RANDOM%_%TIME:~6,2%.bak >nul 2>&1

rc.exe /nologo %E2_VER_RC% /fo build\Explorer2.res src\Explorer2.rc
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%

rem The slowest translation units come first: /MP compiles the list in order, so a heavy file at the end would start only when everything else is done.
cl.exe /nologo /MP /std:c++20 /O2 /utf-8 /EHsc /W3 %E2_VER_CL% ^
    src\EdaReaders.cpp ^
    src\EdaReadersAsicBitstream.cpp ^
    src\EdaReadersScopeAuto.cpp ^
    src\DocReaders.cpp ^
    src\DocReadersSecurityBin.cpp ^
    src\DocReadersSciAiData.cpp ^
    src\DocReadersAudioMedia.cpp ^
    src\Mesh3DReaders.cpp ^
    src\Mesh3DReadersCadBrep.cpp ^
    src\Mesh3DReadersRiggedEngine.cpp ^
    src\ArchiveReaders.cpp ^
    src\ImageFormatLoader.cpp ^
    src\ExplorerApp.cpp ^
    src\ExplorerAppRender.cpp ^
    src\SelfTestSuite.cpp ^
    src\FormatTestsImages.cpp ^
    src\FormatTestsDocs.cpp ^
    src\FormatTestsArchives.cpp ^
    src\FormatTests3D.cpp ^
    src\FormatTestsEda.cpp ^
    src\FormatTestsDocsSystem.cpp ^
    src\FormatTests3DCadSci.cpp ^
    src\FormatTests3DGameConsole.cpp ^
    src\FormatTests3DRiggedMesh.cpp ^
    src\FormatTests3DTilesCfd.cpp ^
    src\FormatTestsImagesStudioRaw.cpp ^
    src\FormatTestsImagesGpuGame.cpp ^
    src\FormatTestsImagesRasterHdr.cpp ^
    src\FormatTestsImagesHomeCompMobile.cpp ^
    src\FormatTestsEdaVlsiFpga.cpp ^
    src\FormatTestsEdaWaveformsBus.cpp ^
    src\FormatTestsEdaKiCadPld.cpp ^
    src\FormatTestsEdaPldRfVlsi.cpp ^
    src\FormatTestsDocsAnalyticsForensics.cpp ^
    src\FormatTestsDocsGameLoc.cpp ^
    src\FormatTestsDocsSubPcapTracker.cpp ^
    src\FormatTestsDocsAndroidAudioSys.cpp ^
    src\FormatTestsDocsCaptionsAudio.cpp ^
    src\FormatTestsDocsOfficeLegacy.cpp ^
    src\FormatTestsMedia.cpp ^
    src\FormatTestsArchivesSystemPak.cpp ^
    src\FormatTestsArchivesRetroEngine.cpp ^
    src\FormatTestsArchivesPkgMiddleware.cpp ^
    src\FormatTestsArchivesFirmware.cpp ^
    src\FormatTestsArchivesComics.cpp ^
    src\Mesh3DReadersEngineeringGame.cpp ^
    src\Mesh3DReadersTilesCfd.cpp ^
    src\Mesh3DReadersVoxelSci.cpp ^
    src\Mesh3DReadersSkeletalScene.cpp ^
    src\Mesh3DReadersConsoleGame.cpp ^
    src\EdaReadersVlsiWave.cpp ^
    src\EdaReadersFpgaBoard.cpp ^
    src\EdaReadersSiliconDiag.cpp ^
    src\EdaReadersCircuitBench.cpp ^
    src\EdaReadersPldRfVlsi.cpp ^
    src\ImageReadersWorkstationRetro.cpp ^
    src\ImageReadersHomeCompMobile.cpp ^
    src\ImageReadersConsoleRetro.cpp ^
    src\ImageReadersGameTextures.cpp ^
    src\DocReadersAnalyticsForensics.cpp ^
    src\DocReadersAndroidAudioSys.cpp ^
    src\DocReadersCatalogRpg.cpp ^
    src\DocReadersGameWorldLoc.cpp ^
    src\ArchiveReadersSystemRetro.cpp ^
    src\ArchiveReadersPkgMiddleware.cpp ^
    src\ArchiveReadersClassicPak.cpp ^
    src\ArchiveReadersEnginePak.cpp ^
    src\ArchiveReadersStrategyFpsPak.cpp ^
    src\ArchiveReadersFirmware.cpp ^
    src\StreamCodecs.cpp ^
    src\Model3DViewer.cpp ^
    src\EdaViewer.cpp ^
    src\SpreadsheetDocViewer.cpp ^
    src\ArchiveExplorer.cpp ^
    src\FileContentPane.cpp ^
    src\FileLockInspector.cpp ^
    src\FileEngine.cpp ^
    src\TransferManager.cpp ^
    src\FtpClient.cpp ^
    src\SelfTestVcs.cpp ^
    src\main.cpp ^
    src\ImageCache.cpp ^
    src\ShellMenuEmulator.cpp ^
    src\MediaPlayer.cpp ^
    src\MediaConvert.cpp ^
    src\HardwareInfo.cpp ^
    src\ProgramsInfo.cpp ^
    src\Monitoring.cpp ^
    src\LanScanner.cpp ^
    src\GitIntegration.cpp ^
    src\SvnWorkingCopy.cpp ^
    src\ToolProcess.cpp ^
    src\RepoBrowser.cpp ^
    src\NetShares.cpp ^
    src\BackupManager.cpp ^
    src\NotepadViewer.cpp ^
    src\HexViewer.cpp ^
    src\PdfViewer.cpp ^
    src\ZipDeflate.cpp ^
    src\AppLog.cpp ^
    src\WinRtShim.cpp ^
    src\Win7ApiShims.cpp ^
    /Fo:build\ ^
    /Fe:Explorer2.exe ^
    /link /SUBSYSTEM:WINDOWS build\Explorer2.res ^
    kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib shlwapi.lib ole32.lib oleaut32.lib comctl32.lib d2d1.lib dwrite.lib windowscodecs.lib mfplat.lib mfuuid.lib wininet.lib ws2_32.lib cfgmgr32.lib crypt32.lib bcrypt.lib setupapi.lib version.lib mpr.lib ^
    delayimp.lib /DELAYLOAD:mfplat.dll
set "E2_LINK_RC=%ERRORLEVEL%"

rem Windows 7 / N-edition guard: never link WindowsApp.lib (or other umbrella libs). They import kernel32
rem functions through api-ms-win-core-*.dll API sets that Windows 7 does not have, and the exe then fails to start
rem there with "api-ms-win-core-heap-l2-1-0.dll was not found". mfplat.dll must stay delay-loaded (absent on
rem Windows N editions without the Media Feature Pack). tools\check_imports.ps1 fails the build otherwise.
if "%E2_LINK_RC%"=="0" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\check_imports.ps1" -Exe Explorer2.exe
    if errorlevel 1 exit /b 1
)

if "%E2_LINK_RC%"=="0" (
    del /Q build\Explorer2.running*.bak >nul 2>&1
    echo Build succeeded: Explorer2.exe
) else (
    echo Build failed with code %E2_LINK_RC%
    exit /b %E2_LINK_RC%
)
exit /b 0

:no_toolchain
echo Visual Studio with the "Desktop development with C++" workload was not found.
echo Install it, or run build.bat from an "x64 Native Tools Command Prompt for VS".
exit /b 1
