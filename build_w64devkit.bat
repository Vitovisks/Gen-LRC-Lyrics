@echo off
setlocal
cd /d "%~dp0"
where g++ >nul 2>nul
if errorlevel 1 (
    echo ERRO: g++ nao foi encontrado. Abra pelo terminal do w64devkit.
    pause
    exit /b 1
)
set "ARCH="
for /f %%i in ('g++ -dumpmachine') do echo %%i | findstr /i "i686" >nul || set "ARCH=-m32"
set "FLAGS=%ARCH% -std=c++17 -O2 -s -static -static-libgcc -static-libstdc++"
if not exist saida mkdir saida
g++ %FLAGS% -shared -o "saida\gen_lrclyrics.dll" src\gen_lrclyrics.cpp src\lrc_common.cpp src\lrc_document.cpp src\lrc_manager.cpp src\lrc_files.cpp src\lrc_session.cpp src\lrc_editor.cpp src\lrc_validator.cpp src\lrc_validator_window.cpp -lgdi32 -lcomdlg32 -lcomctl32 -luser32 -lshell32 -lole32
if errorlevel 1 (
    echo A compilacao falhou. Copie a mensagem de erro e envie para analise.
    pause
    exit /b 1
)
echo SUCESSO! DLL criada em saida\gen_lrclyrics.dll
pause
