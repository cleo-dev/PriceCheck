@echo off
rem Builds tests\ui_preview.cpp into x64\preview\. See the top of that file for its use.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
cd /d "%~dp0.."
if not exist x64\preview mkdir x64\preview
set "SRC=Plugins\PriceCheck\src"
set "UI=sdk\imgui"
cl /nologo /std:c++20 /utf-8 /EHsc /O1 /MD /MP2 /DPLUGIN_EXPORTS /D_CRT_SECURE_NO_WARNINGS /Isdk /Fox64\preview\ /Fex64\preview\ui_preview.exe ^
  tests\ui_preview.cpp %SRC%\GameData.cpp %SRC%\Words.cpp %SRC%\ItemParser.cpp %SRC%\TradeQuery.cpp %SRC%\HttpClient.cpp %SRC%\TradeService.cpp %SRC%\ItemCopier.cpp %SRC%\Files.cpp %SRC%\Session.cpp %SRC%\DataStore.cpp %SRC%\Images.cpp %SRC%\Trends.cpp ^
  %UI%\imgui.cpp %UI%\imgui_draw.cpp %UI%\imgui_tables.cpp %UI%\imgui_widgets.cpp /link d3d11.lib || exit /b 1
