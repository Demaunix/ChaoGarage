@echo off
setlocal
pushd "%~dp0" || exit /b 1
where cl >nul 2>nul || (
  echo Open an x86 Native Tools Command Prompt for Visual Studio and try again.
  popd
  exit /b 1
)
if not exist runtime mkdir runtime
if not exist obj mkdir obj
cl /nologo /LD /O2 /W4 /Foobj\runtime.obj runtime.cpp /link user32.lib /MACHINE:X86 /DEF:exports.def /OUT:runtime\starter_runtime.dll /IMPLIB:obj\starter_runtime.lib
if errorlevel 1 (
  popd
  exit /b 1
)
popd
