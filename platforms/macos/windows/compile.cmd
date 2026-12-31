@echo off
rem SPDX-FileCopyrightText: 2026 NERV Systems Lab
rem SPDX-License-Identifier: AGPL-3.0-only
setlocal
cd /d "%~dp0"
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /codepage:65001 /target:winexe /platform:anycpu /optimize+ /win32icon:Xtrim.ico /win32manifest:app.manifest /out:root\Xtrim.exe /r:System.Web.Extensions.dll /r:System.Security.dll /r:root\Microsoft.Web.WebView2.Core.dll /r:root\Microsoft.Web.WebView2.WinForms.dll Xtrim.cs Release.cs
if errorlevel 1 exit /b %errorlevel%
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /codepage:65001 /target:exe /platform:anycpu /optimize+ /out:InstallFiles.exe InstallFiles.cs
exit /b %errorlevel%
