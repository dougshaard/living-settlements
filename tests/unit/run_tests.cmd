@echo off
rem Living Settlements -- builds and runs the unit tests of plugin\src\domain
rem (and the pure part of core\LifecycleGate) with the VS2010 x64 compiler,
rem the same toolset as the plugin. The game is not needed.
rem
rem   tests\unit\run_tests.cmd <output folder that does not exist yet>
rem
rem Binaries and objects go to the output folder, so nothing in tests\unit is
rem overwritten. Each suite prints "N verificacoes, M falhas".
setlocal EnableDelayedExpansion
if "%~1"=="" (echo usage: run_tests.cmd ^<new output folder^> & exit /b 92)
set "OUT=%~f1"
set "D=..\..\plugin\src\domain"
call "C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC\bin\amd64\vcvars64.bat"
if errorlevel 1 (echo VCVARS64 FAILED & exit /b 90)
if exist "%OUT%" (echo OUT DIR ALREADY EXISTS: %OUT% & exit /b 91)
mkdir "%OUT%"
cd /d "%~dp0"
echo cwd=%CD%

call :one test_reservation "%D%\ReservationManager.cpp"
call :one test_debouncer "%D%\Debouncer.cpp"
call :one test_writefence
call :one test_requests "%D%\Requests.cpp"
call :one test_housepolicy "%D%\HousePolicy.cpp"
call :one test_patrolroute "%D%\PatrolRoute.cpp"
call :one test_barrackspolicy "%D%\BarracksPolicy.cpp"
call :one test_equippolicy "%D%\EquipPolicy.cpp"
call :one test_haulpolicy "%D%\HaulPolicy.cpp"
call :one test_veinlist "%D%\VeinList.cpp"
call :one test_carrierroute "%D%\CarrierRoute.cpp"
echo ALL DONE
exit /b 0

:one
set "T=%~1"
shift
set "SRCS="
:collect
if "%~1"=="" goto build
set "SRCS=!SRCS! %1"
shift
goto collect
:build
mkdir "%OUT%\%T%"
echo.
echo ===== %T% =====
cl /nologo /EHsc /W4 /I..\..\plugin\src!SRCS! %T%.cpp /Fe"%OUT%\%T%.exe" /Fo"%OUT%\%T%\\"
echo COMPILE_EXIT[%T%]=!errorlevel!
if not exist "%OUT%\%T%.exe" (echo NO_EXE[%T%] & goto :eof)
"%OUT%\%T%.exe"
echo RUN_EXIT[%T%]=!errorlevel!
goto :eof
