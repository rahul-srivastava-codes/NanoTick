@echo off
setlocal enabledelayedexpansion

set "ROOT_DIR=%~dp0.."
for %%I in ("%ROOT_DIR%") do set "ROOT_DIR=%%~fI"
set "LOG_DIR=%ROOT_DIR%\logs"
if not exist "%LOG_DIR%" mkdir "%LOG_DIR%"
set "LOG_FILE=%LOG_DIR%\test_suite.log"

echo [%date% %time%] [INFO] [TEST_SUITE] Starting full test pyramid > "%LOG_FILE%"

for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*") do (
    if exist "%%D\mingw64\bin\g++.exe" set "PATH=%%D\mingw64\bin;!PATH!"
)
for /d %%D in ("%USERPROFILE%\.local\cmake\cmake-*") do (
    if exist "%%D\bin\cmake.exe" set "PATH=%%D\bin;!PATH!"
)

set "GEN_ARGS="
where ninja >nul 2>&1 && set "GEN_ARGS=-G Ninja"

echo [1/6] Building C++20 backend (Unit, Integration, E2E targets)...
cmake -S "%ROOT_DIR%\backend" -B "%ROOT_DIR%\backend\build" %GEN_ARGS% -DCMAKE_BUILD_TYPE=Release >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CMAKE_CONFIGURE] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)
cmake --build "%ROOT_DIR%\backend\build" --parallel >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CMAKE_BUILD] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [2/6] Running C++20 Unit Tests (ctest -L unit)...
ctest --test-dir "%ROOT_DIR%\backend\build" -L unit --output-on-failure >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CPP_UNIT_TESTS] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [3/6] Running C++20 Integration Tests (ctest -L integration)...
ctest --test-dir "%ROOT_DIR%\backend\build" -L integration --output-on-failure >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CPP_INTEGRATION_TESTS] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [4/6] Running C++20 Network E2E Tests (ctest -L e2e)...
ctest --test-dir "%ROOT_DIR%\backend\build" -L e2e --output-on-failure >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CPP_E2E_TESTS] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [5/6] Running Frontend Vitest, TypeScript Check, and Vite Build...
pushd "%ROOT_DIR%\frontend"
call npm test >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [FRONTEND_VITEST] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    popd
    exit /b 1
)
call npm run typecheck >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [FRONTEND_TSC] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    popd
    exit /b 1
)
call npm run build >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [FRONTEND_BUILD] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    popd
    exit /b 1
)
popd

echo [6/6] Running Full-Stack Node E2E Suite (Engine + WebSocket + REST + Logs)...
node "%ROOT_DIR%\scripts\e2e_fullstack.mjs" >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [FULLSTACK_E2E] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

type "%LOG_FILE%"
echo.
echo [NanoTick] ALL UNIT, INTEGRATION, AND E2E TESTS PASSED. (Log: %LOG_FILE%)
endlocal
