@echo off
setlocal enabledelayedexpansion

set "ROOT_DIR=%~dp0.."
for %%I in ("%ROOT_DIR%") do set "ROOT_DIR=%%~fI"
set "LOG_DIR=%ROOT_DIR%\logs"
if not exist "%LOG_DIR%" mkdir "%LOG_DIR%"
set "LOG_FILE=%LOG_DIR%\build_backend.log"

echo [%date% %time%] [INFO] [BUILD_BACKEND] Starting backend build > "%LOG_FILE%"

for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*") do (
    if exist "%%D\mingw64\bin\g++.exe" set "PATH=%%D\mingw64\bin;!PATH!"
)
for /d %%D in ("%USERPROFILE%\.local\cmake\cmake-*") do (
    if exist "%%D\bin\cmake.exe" set "PATH=%%D\bin;!PATH!"
)

where cmake >nul 2>&1 || (
    echo [FAIL] [TOOLCHAIN] cmake not found in PATH.>> "%LOG_FILE%"
    echo [FAIL] [TOOLCHAIN] cmake not found in PATH.
    exit /b 1
)

set "GEN_ARGS="
where ninja >nul 2>&1 && set "GEN_ARGS=-G Ninja"

echo [NanoTick] [1/4] Configuring C++20 backend...
cmake -S "%ROOT_DIR%\backend" -B "%ROOT_DIR%\backend\build" %GEN_ARGS% -DCMAKE_BUILD_TYPE=Release >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CMAKE_CONFIGURE] Failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [NanoTick] [2/4] Building backend targets...
cmake --build "%ROOT_DIR%\backend\build" --parallel >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CMAKE_BUILD] Compilation or linking failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [NanoTick] [3/4] Running GoogleTest suite...
ctest --test-dir "%ROOT_DIR%\backend\build" --output-on-failure >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [CTEST] One or more GoogleTests failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

echo [NanoTick] [4/4] Running Tick-to-Trade benchmark...
"%ROOT_DIR%\backend\build\nanotick_bench.exe" >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [BENCHMARK] Benchmark execution failed. See %LOG_FILE%
    type "%LOG_FILE%"
    exit /b 1
)

type "%LOG_FILE%"
echo [NanoTick] Backend build, tests, and benchmarks succeeded. (Log: %LOG_FILE%)
endlocal
