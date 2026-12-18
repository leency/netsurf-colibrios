@echo off
REM Build the NetSurf web-stability autotest (SPHINX C--).
REM
REM C-- resolves the ColibriOS C-- library as "../lib/...", relative to the
REM source, so the sources are staged into the cmm tree next to that lib rather
REM than compiled in place. The compiler also needs CRLF line endings: given LF
REM input it silently produces a 0-byte output ("unable to write output file"),
REM so the staging step converts them.
setlocal
set CMM=C:\Kolibri\Infrastructure\C--\c--.exe
set STAGE=C:\Kolibri\git\programs\cmm\webtest

if not exist "%STAGE%" mkdir "%STAGE%"
for %%f in (autotest.c) do powershell -NoProfile -Command "$t = [IO.File]::ReadAllText('%%f') -replace \"`r`n\", \"`n\" -replace \"`n\", \"`r`n\"; [IO.File]::WriteAllText('%STAGE%\%%f', $t)"

pushd "%STAGE%"
del autotest.com 2>nul
"%CMM%" autotest.c
popd

if exist "%STAGE%\autotest.com" (
	copy /y "%STAGE%\autotest.com" autotest.kex >nul
	copy /y autotest.kex autotest >nul
	echo Built autotest.kex
) else (
	echo BUILD FAILED
)
del warning.txt 2>nul
endlocal
