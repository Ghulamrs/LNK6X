@echo off
rem  The oracle probes, on the box: cl6x assembles every tests\probes\*.s, lnk6x links the images
rem  listed in links.txt against the command files in tests\cmd, and ofd6x, dis6x and nm6x record
rem  what each one turned out to be. Nothing of this project's own is built or tested here - the
rem  point is to write down what TI's tools do, for the Mac side to read.
rem  Usage: probe.cmd <tree root>    -> <root>\build\probe
setlocal enabledelayedexpansion
if "%~1"==":shard" goto :shard
if "%~1"=="" (echo probe.cmd: needs the tree root & exit /b 2)
rem  CCS 7.4 on the box: the C6000 code generation tools, and the runtime built as
rem  VM6747/tests/ti.sh says. Override either by setting it before calling.
if "%CGT%"=="" set CGT=C:\ti\ccsv7\tools\compiler\ti-cgt-c6000_8.2.2\bin
if "%TILIB%"=="" set TILIB=C:\Users\GRA\Documents\VM6747\tilib
set PATH=%CGT%;%PATH%
cd /d "%~1"
if not exist build\probe mkdir build\probe
cd build\probe
del /q *.* 2>nul
set PROBES=..\..\tests\probes
set CMDS=..\..\tests\cmd
set MV=-mv6740 --abi=eabi
set fail=0

rem  Assembling and linking are each sharded across the box with par.cmd, the links after the
rem  objects they read; a shard prints *-FAILED and the parent reads its log for one.
call "%~dp0par.cmd" 6 "%~f0" asm > stage.log & type stage.log & findstr /C:"-FAILED" stage.log >nul && set fail=1
call "%~dp0par.cmd" 6 "%~f0" links > stage.log & type stage.log & findstr /C:"-FAILED" stage.log >nul && set fail=1
del /q stage.log

rem  The far-call probes again, linked by CCS 5.5's lnk6x 7.4.4 - the kernels' linker, which
rem  LNK6x's --cgt=7.4.4 follows - into <name>-744.out and .map. links744.txt lists them; a box
rem  with no CCS 5.5 says NO-CGT744 and skips them rather than failing.
if "%CG744%"=="" set CG744=C:\ti\ccsv5\tools\compiler\c6000_7.4.4\bin
rem  7.4.4's runtime, built by mklib into C:\ti\c6747-lib (C++Optimize's c6747-levels), copied
rem  here under a name of its own so that the bed can tell it from 8.2.2's
if "%TILIB744%"=="" set TILIB744=C:\ti\c6747-lib
if exist "%CG744%\lnk6x.exe" (
    copy /y "%TILIB744%\rts6740_elf_eh.lib" rts6740_elf_eh-744.lib >nul 2>&1 || echo NO-RTS744
    for /f "usebackq tokens=1,2,3,* delims=|" %%a in ("%PROBES%\links744.txt") do (
        set objs=
        for %%o in (%%d) do set objs=!objs! %%o.obj
        "%CG744%\lnk6x.exe" %MV% -i . %CMDS%\%%b !objs! %%c -o %%a-744.out -m %%a-744.map > %%a-744.lnk 2>&1 || (echo LINK744-FAILED %%a & set fail=1)
        if exist %%a-744.out dis6x %%a-744.out > %%a-744.out.dis 2>&1
    )
) else echo NO-CGT744

rem  q10: an archive of exactly two members, one of them never referenced. TI's own runtime
rem  answers this too (q07), but not in isolation and not with a marker to look for.
ar6x -r q10.lib q10-ar-used.obj q10-ar-unused.obj > q10.lib.log 2>&1 || (echo AR-FAILED & set fail=1)
if exist q10.lib ofd6x -x -o=q10.lib.xml q10.lib > nul 2>&1
rem  q41: a library whose one member keeps `_lock` for itself, for TI COFF's underscore matching (bad.sh)
ar6x -r q41.lib q41-coff-lib.obj > q41.lib.log 2>&1 || (echo AR-FAILED q41 & set fail=1)
lnk6x %MV% -i %TILIB% %CMDS%\flat.cmd q10-ar-main.obj q10.lib --ram_model -o q10-ar.out -m q10-ar.map > q10-ar.lnk 2>&1 || (echo LINK-FAILED q10-ar & set fail=1)
if exist q10-ar.out (
    ofd6x -x -o=q10-ar.out.xml q10-ar.out > nul 2>&1
    dis6x q10-ar.out > q10-ar.out.dis 2>&1
    nm6x q10-ar.out > q10-ar.out.nm 2>&1
)

rem  the runtime the two library probes link against. It is TI's, not this project's, so it is
rem  not checked in - but the Mac side cannot link q05-model-rom or q07 without it, and copying
rem  it back beside the objects is what lets tests\run.sh compare every image rather than eight.
copy /y "%TILIB%\rts6740_elf_eh.lib" . >nul 2>&1 || echo NO-RTS

rem  the versions that made all this, so a difference later can be dated
cl6x --compiler_revision > versions.txt 2>&1
lnk6x --help 2>&1 | findstr /C:"Version" >> versions.txt
if %fail%==1 (echo PROBE-FAILED & exit /b 1)
echo PROBE-DONE

exit /b 0

rem  One shard of one stage: every Nth item, from build\probe, the parent's variables inherited.
:shard
set K=%~2
set N=%~3
set /a I=0
goto :%~4

rem  assemble: the linker's input, as TI's own assembler writes it
:asm
for %%f in (%PROBES%\*.s) do (
    set /a I+=1, M=I %% N + 1
    if !M!==!K! (
        cl6x %MV% --no_compress --symdebug:none -c %%f --output_file=%%~nf.obj > %%~nf.asm 2>&1 || echo ASM-FAILED %%~nf
        if exist %%~nf.obj (
            ofd6x -x -o=%%~nf.obj.xml %%~nf.obj > nul 2>&1
            dis6x %%~nf.obj > %%~nf.obj.dis 2>&1
        )
    )
)
exit /b 0

rem  link: each line of links.txt is name | command file | extra flags | objects
:links
for /f "usebackq tokens=1,2,3,* delims=|" %%a in ("%PROBES%\links.txt") do (
    set /a I+=1, M=I %% N + 1
    if !M!==!K! (
        set objs=
        for %%o in (%%d) do set objs=!objs! %%o.obj
        lnk6x %MV% -i %TILIB% %CMDS%\%%b !objs! %%c -o %%a.out -m %%a.map > %%a.lnk 2>&1 || echo LINK-FAILED %%a
        if exist %%a.out (
            ofd6x -x -o=%%a.out.xml %%a.out > nul 2>&1
            dis6x %%a.out > %%a.out.dis 2>&1
            nm6x %%a.out > %%a.out.nm 2>&1
        )
    )
)
exit /b 0
