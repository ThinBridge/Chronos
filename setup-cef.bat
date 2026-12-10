@echo "+=====================================================+"
@echo "| This script setups the following CEF directories.   |"
@echo "| Run this script to start developing Chronos.        |"
@echo "|                                                     |"
@echo "|  Chronos/                                           |"
@echo "|  +- cef-cache    ... Cache & build dir              |"
@echo "|  +- lib          ... Static lib (Debug)             |"
@echo "|  +- rlib         ... Static lib (Release)           |"
@echo "|  +- include      ... Header file                    |"
@echo "|  +- D32                                             |"
@echo "|  +- R32                                             |"
@echo "+=====================================================+"

set BASEDIR=%~dp0
IF NOT DEFINED CEFVER (
  echo Use the default CEF version.
  echo To build with a newer CEF version, set CEFVER explicitly.
  set CEFVER=cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_windows32_minimal
)
set CEFHOST=https://cef-builds.spotifycdn.com

setlocal

if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" (
  call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
  call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
)

@REM -----------------
@REM Cleanup directory
@REM -----------------
cd "%BASEDIR%"
cmake -E rm -rf include lib rlib D32 R32
cmake -E make_directory include lib rlib D32 R32
cmake -E make_directory cef-cache

@REM -------------------------
@REM Download CEF distribution
@REM -------------------------
@REM The CEF builds site distributes either .tar.xz or .tar.bz2 depending on the version
@REM (for example 156.0.34 is .tar.xz only, 158.0.3 is .tar.bz2 only), so try .tar.xz first, then .tar.bz2.
@REM Check CMakeLists.txt rather than the folder, so a broken or nested extraction is redone.
IF NOT EXIST "cef-cache\%CEFVER%\CMakeLists.txt" (
	cd cef-cache
	IF NOT EXIST "%CEFVER%.tar.xz" IF NOT EXIST "%CEFVER%.tar.bz2" (
		powershell -NoProfile -C "foreach ($e in 'tar.xz', 'tar.bz2') { $n = '%CEFVER%.' + $e; try { (New-Object Net.WebClient).DownloadFile('%CEFHOST%/' + $n, $n); Write-Host ('Downloaded: ' + $n); break } catch { Write-Host ('Not available: ' + $n); Remove-Item -LiteralPath $n -ErrorAction SilentlyContinue } }"
	)
	IF EXIST "%CEFVER%.tar.xz" (
		cmake -E tar -xf "%CEFVER%.tar.xz"
	) ELSE IF EXIST "%CEFVER%.tar.bz2" (
		cmake -E tar -xf "%CEFVER%.tar.bz2"
	)
	cd "%BASEDIR%"
)
IF NOT EXIST "cef-cache\%CEFVER%\CMakeLists.txt" (
	echo ERROR: cef-cache\%CEFVER%\CMakeLists.txt not found. Download or extraction failed.
	exit /b 1
)

@echo =========== Current CEF cache folder ==================
@dir "%BASEDIR%\cef-cache"
@echo =======================================================

@REM ------------------
@REM Build CEF binaries
@REM ------------------
cd "%BASEDIR%\cef-cache\%CEFVER%"
cmake -B build -D USE_ATL=Off -DUSE_SANDBOX=Off -A Win32 -DCMAKE_C_FLAGS="/utf-8" -DCMAKE_CXX_FLAGS="/utf-8" .
cmake --build build
cmake --build build --config Release

@REM ------------------
@REM Install CEF assets
@REM ------------------
cd "%BASEDIR%"
cmake -E copy_directory "cef-cache\%CEFVER%\include" include
cmake -E copy_directory "cef-cache\%CEFVER%\build\libcef_dll_wrapper\Release" rlib
cmake -E copy_directory "cef-cache\%CEFVER%\build\libcef_dll_wrapper\Debug" lib
cmake -E copy "cef-cache\%CEFVER%\Release\libcef.lib" rlib
cmake -E copy "cef-cache\%CEFVER%\Release\libcef.lib" lib

cmake -E copy_directory "cef-cache\%CEFVER%\Release" D32
cmake -E copy_directory "cef-cache\%CEFVER%\Release" R32
cmake -E copy_directory "cef-cache\%CEFVER%\Resources" D32
cmake -E copy_directory "cef-cache\%CEFVER%\Resources" R32

endlocal
