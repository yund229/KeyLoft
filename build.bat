@echo off
rem KeyLoft Windows build script (run from "x64 Native Tools Command Prompt for VS")
rem or let the script locate vcvars itself:
if "%VCINSTALLDIR%"=="" (
    for %%v in (
        "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
        "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvars64.bat"
    ) do (
        if exist %%v call %%v >nul 2>&1
    )
)
if "%VCINSTALLDIR%"=="" (
    echo error: run from a Visual Studio developer prompt, or install VS 2019+
    exit /b 1
)

cl /nologo /O2 /W3 /std:c11 /D_CRT_SECURE_NO_WARNINGS ^
   /Fe:keyloft-server.exe ^
   src\main.c src\resp.c src\db.c src\commands.c src\aof.c src\eventloop.c
if errorlevel 1 exit /b 1

cl /nologo /O2 /W3 /std:c11 /D_CRT_SECURE_NO_WARNINGS ^
   /Fe:kl_tests.exe ^
   tests\tests_main.c tests\test_resp.c tests\test_db.c tests\test_integration.c ^
   src\resp.c src\db.c src\commands.c src\aof.c src\eventloop.c
if errorlevel 1 exit /b 1

echo build ok. run kl_tests.exe to verify.
