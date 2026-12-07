@echo off
rem Builds Nox with MinGW: mingw32-make and gcc must be on PATH.
rem Arguments are passed on to make, for example: make.bat clean
rem
rem With a POSIX shell on PATH (MSYS2, Git for Windows) make runs its
rem commands in it; otherwise it runs them in cmd, where the helper
rem scripts rm.bat and mkdir.bat stand in for the POSIX commands.
where sh >nul 2>nul
if errorlevel 1 goto cmd
mingw32-make CC=gcc "RM=rm -f" CP=cp NM=nox.exe %*
goto :eof
:cmd
mingw32-make CC=gcc RM=rm.bat MKDIR=mkdir.bat CP=cp.bat NM=nox.exe %*
