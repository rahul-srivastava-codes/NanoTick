@echo off
setlocal enabledelayedexpansion

set "ROOT_DIR=%~dp0"
if "%ROOT_DIR:~-1%"=="\" set "ROOT_DIR=%ROOT_DIR:~0,-1%"
set "LOG_DIR=%ROOT_DIR%\logs"
if not exist "%LOG_DIR%" mkdir "%LOG_DIR%"
set "ENGINE_LOG=%LOG_DIR%\nanotick_engine.log"

:: Prepend WinLibs GCC & portable CMake if present
for /d %%D in ("%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*") do (
    if exist "%%D\mingw64\bin\g++.exe" set "PATH=%%D\mingw64\bin;!PATH!"
)
for /d %%D in ("%USERPROFILE%\.local\cmake\cmake-*") do (
    if exist "%%D\bin\cmake.exe" set "PATH=%%D\bin;!PATH!"
)

echo ============================================================
echo   NanoTick End-to-End Market-Making ^& Tick-to-Trade Engine
echo ============================================================

set "ENGINE_EXE=%ROOT_DIR%\backend\build\nanotick_engine.exe"
if not exist "%ENGINE_EXE%" (
    if exist "%ROOT_DIR%\backend\build\Release\nanotick_engine.exe" (
        set "ENGINE_EXE=%ROOT_DIR%\backend\build\Release\nanotick_engine.exe"
    ) else (
        echo [1/3] C++20 engine not built yet. Building backend...
        call "%ROOT_DIR%\scripts\build_backend.bat"
        if errorlevel 1 (
            echo [FAIL] [BACKEND_BUILD] Build failed. Inspect %LOG_DIR%\build_backend.log
            pause
            exit /b 1
        )
        if exist "%ROOT_DIR%\backend\build\Release\nanotick_engine.exe" (
            set "ENGINE_EXE=%ROOT_DIR%\backend\build\Release\nanotick_engine.exe"
        )
    )
) else (
    echo [1/3] Found C++20 engine binary: %ENGINE_EXE%
)

if not exist "%ROOT_DIR%\frontend\node_modules" (
    echo [2/3] Installing React frontend dependencies...
    pushd "%ROOT_DIR%\frontend"
    call npm install >> "%LOG_DIR%\build_frontend.log" 2>&1
    if errorlevel 1 (
        popd
        echo [FAIL] [NPM_INSTALL] Failed! Inspect %LOG_DIR%\build_frontend.log
        pause
        exit /b 1
    )
    popd
) else (
    echo [2/3] Found frontend dependencies in frontend\node_modules
)

echo [3/3] Starting C++20 Engine (ws://127.0.0.1:8080/ws) and React UI (http://localhost:5173)...

start "NanoTick C++20 Engine" cmd /k ""%ENGINE_EXE%" --port 8080 --rate 25000 --log-file "%ENGINE_LOG%""
timeout /t 2 /nobreak >nul

start "NanoTick React Dashboard" cmd /k "cd /d "%ROOT_DIR%\frontend" && npm run dev -- --port 5173"
timeout /t 2 /nobreak >nul

start "" "http://localhost:5173"

echo.
echo [NanoTick] All services launched!
echo   - C++20 Engine WebSocket : ws://127.0.0.1:8080/ws
echo   - C++20 Engine Logs API  : http://127.0.0.1:8080/api/logs
echo   - Persistent Engine Log  : %ENGINE_LOG%
echo   - React Dashboard        : http://localhost:5173
echo Close the two spawned console windows to stop the services.
endlocal
