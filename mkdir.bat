@echo off
rem mkdir -p for cmd: creates directories with their parents, ignoring
rem options (-p) and directories that already exist.
for %%d in (%*) do (
  if not "%%~d"=="-p" if not exist "%%~fd" mkdir "%%~fd"
)
