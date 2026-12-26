@echo off
rem Builds and runs the tests:  tests\run.cmd [--live]
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
cd /d "%~dp0.."
if not exist x64\tests mkdir x64\tests
set "SRC=Plugins\PriceCheck\src"
cl /nologo /c /std:c++20 /utf-8 /EHsc /W4 /O2 /MD /MP2 /D_CRT_SECURE_NO_WARNINGS /Fox64\tests\ tests\tests.cpp tests\clipboard_tests.cpp tests\service_tests.cpp ^
  %SRC%\GameData.cpp %SRC%\Words.cpp %SRC%\ItemParser.cpp %SRC%\TradeQuery.cpp %SRC%\HttpClient.cpp %SRC%\TradeService.cpp %SRC%\Files.cpp %SRC%\DataStore.cpp %SRC%\Images.cpp %SRC%\Trends.cpp || exit /b 1
cd x64\tests
link /nologo /out:tests.exe tests.obj GameData.obj Words.obj ItemParser.obj TradeQuery.obj HttpClient.obj TradeService.obj Files.obj DataStore.obj Images.obj Trends.obj d3d11.lib || exit /b 1
link /nologo /out:clipboard_tests.exe clipboard_tests.obj GameData.obj Words.obj ItemParser.obj user32.lib || exit /b 1
link /nologo /out:service_tests.exe service_tests.obj TradeService.obj Files.obj || exit /b 1
cd ..\..
x64\tests\clipboard_tests.exe || exit /b 1
x64\tests\service_tests.exe . || exit /b 1
x64\tests\tests.exe . %*
