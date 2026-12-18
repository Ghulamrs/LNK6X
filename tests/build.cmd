@echo off
rem Remakes align-<version>.obj from align.asm with TI's three cl6x, where this machine has them (off PATH).
rem cl6x writes the build folder into each object, so a rebuild gives the same code in different bytes.
setlocal
cd /d "%~dp0"
"C:\ti\ccsv7\tools\compiler\ti-cgt-c6000_8.2.2\bin\cl6x.exe" -mv6740 --abi=eabi -c align.asm --output_file=align-8.2.2.obj
"C:\ti\ccs2002\ccs\tools\compiler\ti-cgt-c6000_8.3.13\bin\cl6x.exe" -mv6740 --abi=eabi -c align.asm --output_file=align-8.3.13.obj
"C:\ti\ccs2100\ccs\tools\compiler\ti-cgt-c6000_8.5.0.LTS\bin\cl6x.exe" -mv6740 --abi=eabi -c align.asm --output_file=align-8.5.0.LTS.obj
