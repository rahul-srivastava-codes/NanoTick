@echo off
setlocal

set "ROOT_DIR=%~dp0.."
for %%I in ("%ROOT_DIR%") do set "ROOT_DIR=%%~fI"
set "LOG_DIR=%ROOT_DIR%\logs"
if not exist "%LOG_DIR%" mkdir "%LOG_DIR%"
set "LOG_FILE=%LOG_DIR%\build_frontend.log"

echo [%date% %time%] [INFO] [BUILD_FRONTEND] Starting frontend build > "%LOG_FILE%"

pushd "%ROOT_DIR%\frontend" || (
    echo [FAIL] [PATH] Could not enter frontend directory.>> "%LOG_FILE%"
    exit /b 1
)

if not exist "node_modules" (
    echo [NanoTick] [1/3] Installing React frontend dependencies...
    call npm install >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        echo [FAIL] [NPM_INSTALL] Failed! See %LOG_FILE%
        type "%LOG_FILE%"
        popd
        exit /b 1
    )
)

echo [NanoTick] [2/3] Running TypeScript typecheck...
call npm run typecheck >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [TSC_TYPECHECK] TypeScript errors found! See %LOG_FILE%
    type "%LOG_FILE%"
    popd
    exit /b 1
)

echo [NanoTick] [3/3] Building Vite production bundle...
call npm run build >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    echo [FAIL] [VITE_BUILD] Vite build failed! See %LOG_FILE%
    type "%LOG_FILE%"
    popd
    exit /b 1
)

popd
type "%LOG_FILE%"
echo [NanoTick] Frontend build succeeded! (Log: %LOG_FILE%)
endlocal
