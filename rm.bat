@echo off
rem rm for cmd: removes files and directories, ignoring options (-f, -r)
rem and names that do not exist. Forward slashes are fine.
for %%f in (%*) do (
  if exist "%%~ff\" (
    rmdir /s /q "%%~ff"
  ) else if exist "%%~ff" (
    del /q "%%~ff"
  )
)
