@echo off
rem ---------------------------------------------------------------------------
rem ProcessGraph - Windows build (MSVC 2022, x64, Release)
rem
rem   build-windows.bat        build build\ProcessGraph-pxm.dll
rem   build-windows.bat deps   first build PCL-pxi.lib and the 3rd-party libs
rem                            (lcms, lz4, zlib, zstd) into %PCLLIBDIR64%
rem
rem Requires PCLDIR / PCLINCDIR. PCLLIBDIR64 defaults to %PCLDIR%\lib\windows\x64.
rem Flags mirror PCL's vc17 module projects (e.g. Sandbox.vcxproj).
rem ---------------------------------------------------------------------------
setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul || exit /b 1
if "%PCLSRCDIR%"=="" set PCLSRCDIR=%PCLDIR%\src
if "%PCLLIBDIR64%"=="" set PCLLIBDIR64=%PCLDIR%\lib\windows\x64

set DEFS=/DWIN32 /DWIN64 /D_WINDOWS /DUNICODE /D__PCL_WINDOWS /D__PCL_NO_WIN32_MINIMUM_VERSIONS /D__PCL_AVX2 /D__PCL_FMA /D_CRT_SECURE_NO_WARNINGS /D_NDEBUG
rem /EHa is required: PCL translates Win32 structured exceptions into C++
rem exceptions, and C++ exceptions cross the extern "C" core<->module API.
set CFLAGS=/nologo /c /MP /EHa /GR /MD /O2 /Ob2 /Oi /Ot /Oy /GF /GS- /arch:AVX2 /fp:fast /std:c++20 /Zc:__cplusplus /permissive- /wd4996 %DEFS% /I"%PCLINCDIR%" /I"%PCLSRCDIR%\3rdparty"

if /i "%~1"=="deps" (
   if not exist "%PCLLIBDIR64%" mkdir "%PCLLIBDIR64%"
   for %%L in (lcms lz4 zlib zstd) do (
      msbuild "%PCLSRCDIR%\3rdparty\%%L\windows\vc17\%%L.vcxproj" /t:Build -m /nologo /v:m /p:Configuration=Release /p:Platform=x64 || exit /b 1
   )
   rem The PCL repo ships no vc17 project for the core library; build it directly.
   if not exist "%PCLSRCDIR%\pcl\windows\x64\Release" mkdir "%PCLSRCDIR%\pcl\windows\x64\Release"
   pushd "%PCLSRCDIR%\pcl"
   cl %CFLAGS% /W1 /Fo"%PCLSRCDIR%\pcl\windows\x64\Release\\" *.cpp || exit /b 1
   lib /nologo /OUT:"%PCLLIBDIR64%\PCL-pxi.lib" "%PCLSRCDIR%\pcl\windows\x64\Release\*.obj" || exit /b 1
   popd
)

cd /d "%~dp0"
if not exist build\obj mkdir build\obj
cl %CFLAGS% /W3 /Fobuild\obj\ *.cpp || exit /b 1
rem The .map file maps a crash address from the PixInsight console to a function:
rem RVA = (address - DLL load base); low 16 bits of the address = RVA mod 0x10000.
link /nologo /DLL /MACHINE:X64 /SUBSYSTEM:WINDOWS /LARGEADDRESSAWARE /OUT:build\ProcessGraph-pxm.dll /MAP:build\ProcessGraph-pxm.map /IMPLIB:build\obj\ProcessGraph-pxm.lib /LIBPATH:"%PCLLIBDIR64%" build\obj\*.obj ^
   PCL-pxi.lib lz4-pxi.lib zstd-pxi.lib zlib-pxi.lib lcms-pxi.lib kernel32.lib user32.lib gdi32.lib winspool.lib comdlg32.lib advapi32.lib ^
   shell32.lib ole32.lib oleaut32.lib uuid.lib userenv.lib imm32.lib shlwapi.lib ws2_32.lib wldap32.lib mscms.lib winmm.lib crypt32.lib secur32.lib normaliz.lib || exit /b 1
echo Built build\ProcessGraph-pxm.dll
