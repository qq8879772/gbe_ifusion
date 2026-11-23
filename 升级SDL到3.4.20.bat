@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set "ARCHIVE=third-party\deps\common\sdl\sdl.tar.gz"
set "NEWPKG=SDL3420\sdl-3.4.20.tar.gz"
set "DEPSDIR=build\deps\win\vs2026"
set "PREMAKE=third-party\common\win\premake\premake5.exe"

echo.
echo   ==============================================================
echo      SDL 3.4.16  =^>  3.4.20
echo   ==============================================================
echo    · 替换 third-party\deps\common\sdl 里的源码包
echo    · 删除 build\deps\win\vs2026\sdl 后重新解压
echo    · 重编 x64 静态库（SDL_HIDAPI=ON）
echo    · 旧包备份为 sdl-old.tar.gz
echo.
set /p CONFIRM=继续吗? [Y/N] 
if /i not "%CONFIRM%"=="y" goto :end

if not exist "%PREMAKE%" (
  echo [错误] 找不到 %PREMAKE%
  echo        请确认当前目录是 gbe 源码根目录，且 third-party 子模块已拉取
  goto :err
)
if not exist "third-party\deps\common\sdl" (
  echo [错误] 找不到 third-party\deps\common\sdl 目录
  goto :err
)
if not exist "%NEWPKG%" (
  echo [错误] 找不到 %NEWPKG%
  goto :err
)

echo.
echo [1/3] 备份旧压缩包...
if exist "%ARCHIVE%" (
  copy /y "%ARCHIVE%" "third-party\deps\common\sdl\sdl-old.tar.gz" >nul
  echo        已备份为 sdl-old.tar.gz
) else (
  echo        没有旧的 sdl.tar.gz，跳过
)

echo [2/3] 放入 3.4.20 源码包...
copy /y "%NEWPKG%" "%ARCHIVE%" >nul
if errorlevel 1 goto :err

echo [3/3] 清旧解压目录并重编 SDL ...
if exist "%DEPSDIR%\sdl" (
  rmdir /s /q "%DEPSDIR%\sdl"
)
"%PREMAKE%" --file="premake5-deps.lua" --64-build --ext-sdl --build-sdl --clean --os=windows vs2026
if errorlevel 1 (
  echo.
  echo [失败] SDL 重编出错，请看上面的输出
  echo        回滚方法：把 third-party\deps\common\sdl\sdl-old.tar.gz 改回 sdl.tar.gz，再删掉 %DEPSDIR%\sdl
  goto :err
)

echo.
echo   ==============================================================
echo     完成
echo   ==============================================================
echo    SDL 3.4.20 静态库：
echo      %DEPSDIR%\sdl\install64
echo.
echo    接下来重编主项目：
echo      build_win_premake.bat        或自己打开 build\project\vs2026\win\gbe.slnx
echo.
goto :end

:err
echo.
pause
exit /b 1

:end
echo.
pause
exit /b 0
