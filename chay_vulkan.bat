@echo off
rem Build and run with the Vulkan GS (needs the Vulkan SDK installed for the build)
set "AVOPS2_GS=vulkan"
call "%~dp0chay.bat" %*
exit /b %errorlevel%
