<#
  notes.ps1 - what a correct link did by itself: one short note a kind, the lists in the map (lnk6x 1.17).

    .\notes.ps1 [-Bin <toolchain folder>]

  A program of COFF's days - C that asks for intcVectorTable, an assembly file that defines _intcVectorTable and
  branches to _GPIO_ISR, and a command file that places .text, .bss, .cinit, .const and their like but none of
  the sections an EABI compiler writes - links and runs. lnk6x 1.16 said a line a name and a line a section, six
  lines for this program, each longer than the screen; 1.17 says one short line a kind and lists the rest in the
  map (the user, 2026-12-23: "two short notes"):
    both      2 names and 4 sections: the names note word for word, the sections note with its four, each within
              a screen line (120 characters after "lnk6x: note: "), the map's two lists row by row - the
              addresses those of its SECTION ALLOCATION MAP - and the program runs
    no-map    the map cannot be written (its folder is not there): the same notes without "listed in"
    more      .stack left out too, and longer file names: 5 sections, the first of them and "and N more", the
              map lists all five and says .stack is made by the linker
    warning   .const left out: it and .c6xabi.exidx have no relative, and each keeps its warning, as 1.6 wrote
              it; the note counts the three that have one; the map says which is which
    quiet     a command file that places every section, and no underscored name: no note, no list in the map
    refused   a name nothing defines: the names note comes before the refusal, and the refused map lists them
  The objects are made by c90 -c and asm6x, linked by lnk6x with rts6x.lib, and run by sim6747 --run.
  -Bin (c90, asm6x, lnk6x, sim6747, lib\tms6747) defaults to GRIDEd\x64\Release.
  Exit code 0 when every case passes. The work folder (%TEMP%\lnk6x-notes-<pid>) is removed then.
#>
param([string]$Bin = "")
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $here '..\..\..\..')).Path
if (-not $Bin) { $Bin = (Resolve-Path (Join-Path $repo 'GRIDEd\x64\Release')).Path }
$work = Join-Path $env:TEMP "lnk6x-notes-$PID"
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory $work | Out-Null

function Invoke-Exe($exe, [string[]]$a) {
    $ErrorActionPreference = 'Continue'
    $o = & $exe @a 2>&1 | ForEach-Object { "$_" } | Out-String
    return @{ code = $LASTEXITCODE; text = $o.Trim() }
}
function Put($name, [string[]]$lines) { [IO.File]::WriteAllText((Join-Path $work $name), ($lines -join "`r`n") + "`r`n") }
# a command file of two ranges: .vecs in the first, every other section it names in the second
function Put-Cmd($name, [string]$sections) {
    Put $name (@('-c', '-stack 0x1000', '-heap 0x1000', 'MEMORY', '{', '    VECS      : origin = 0xC0000000, length = 0x00001000',
                 '    SHAREDRAM : origin = 0xC0001000, length = 0x000FF000', '}', 'SECTIONS', '{') +
               ($sections -split ' ' | ForEach-Object { if ($_ -eq '.vecs') { "    $_ > VECS" } else { "    $_ > SHAREDRAM" } }) + @('}'))
}
function Invoke-Link($cmd, [string[]]$objs, $out, [string[]]$more = @()) {
    Invoke-Exe (Join-Path $Bin 'lnk6x.exe') (@($cmd) + $objs + @('-i', (Join-Path $Bin 'lib\tms6747'), '-l', 'rts6x.lib', '-o', $out) + $more)
}
function Get-Said($text) { @($text -split "`r?`n" | Where-Object { $_ }) }
function Get-Map($name) { if (Test-Path $name) { [IO.File]::ReadAllText((Join-Path $work $name)) } else { '' } }
# what is wrong with a note's shape: one screen line, and none of 1.16's words
function Test-Short([string[]]$said) {
    foreach ($l in $said) {
        if ($l -like 'lnk6x: note: *' -and $l.Length - 'lnk6x: note: '.Length -gt 120) { "longer than 120 characters: $l" }
        if ($l -like 'lnk6x: note: *' -and $l -match "COFF|EABI|'s SECTIONS") { "1.16's words: $l" }
    }
}
# the map's row of a section in its list of those the file does not place, checked against the SECTION ALLOCATION MAP
function Test-Row([string]$map, [string]$sec, [string]$range, [string]$placed) {
    $e = [regex]::Escape($sec)
    $m = [regex]::Match($map, "(?m)^$e +([0-9a-f]{8})  ([0-9a-f]{8})  $range +$([regex]::Escape($placed))\r?$")
    if (-not $m.Success) { return "the map has no row '$sec <origin> <length> $range $placed'" }
    $head = if ($sec.Length -le 8) { "$e +" } else { "$e \r?\n\* +" }
    if ($map -notmatch "(?m)^${head}0 +$($m.Groups[1].Value) +$($m.Groups[2].Value)") { "the map's row of $sec is not its origin and length in the SECTION ALLOCATION MAP" }
}

# the vector table as CCS 3.x's projects write it: the C names with COFF's underscore, and a table of its own in .rodata
Put 'intvec.asm' @("`t.global _intcVectorTable", "`t.global _GPIO_ISR", "`t.sect `".rodata`"", "limits:`t.word 1,2,3,4",
                   "`t.sect `".vecs`"", "`t.align 1024", "_intcVectorTable:", "`tMVKL _GPIO_ISR,B0", "`tMVKH _GPIO_ISR,B0", "`tB B0",
                   "`tMVKL limits,B1", "`tMVKH limits,B1", "`tNOP 3", "`tNOP", "`tNOP")
Put 'main.c' @('#include <stdio.h>', 'extern unsigned int intcVectorTable[];', 'int ticks = 0;', 'int level = 3;',
               'const char *const words[2] = { "one", "two" };', 'void GPIO_ISR(void) { ticks += level; }', 'typedef void (*vector)(void);',
               'int main(void) { ((vector)intcVectorTable)(); printf("ticks %d %s, off by %u\n", ticks, words[1], (unsigned int)intcVectorTable & 1023u); return ticks; }')
Put 'gone.c' @('extern unsigned int intcVectorTable[];', 'extern int gone;', 'int ticks = 0;', 'void GPIO_ISR(void) { ticks += gone; }',
               'typedef void (*vector)(void);', 'int main(void) { ((vector)intcVectorTable)(); return ticks; }')
Put 'plain.c' @('#include <stdio.h>', 'int main(void) { printf("plain\n"); return 2; }')
$old = '.vecs .text .bss .cinit .const .far .switch .stack .sysmem .cio'
Put-Cmd 'abc.cmd' $old
Put-Cmd 'board-of-1999.cmd' ($old -replace ' \.stack', '')
Put-Cmd 'nc.cmd' ($old -replace ' \.const', '')
Put-Cmd 'all.cmd' '.text .const .switch .cinit .init_array .neardata .rodata .bss .data .far .fardata .cio .stack .sysmem .args .c6xabi.exidx .c6xabi.extab'

$names = 'lnk6x: note: 2 names matched without their leading underscore (_GPIO_ISR, _intcVectorTable)'
$four = '.rodata', '.neardata', '.c6xabi.exidx', '.data'
$beside = @{ '.rodata' = '.bss'; '.neardata' = '.bss'; '.data' = '.bss'; '.c6xabi.exidx' = '.const'; '.stack' = '.bss' }
$results = @()
function Close-Case($name, $why) {
    if ($why.Count) { Write-Host "FAIL $name`n  $($why -join "`n  ")" } else { Write-Host "ok   $name" }
    return [bool]$why.Count
}
Push-Location $work
try {
    $why = @()
    foreach ($s in 'main.c', 'gone.c', 'plain.c') {
        $b = Invoke-Exe (Join-Path $Bin 'c90.exe') @('-nologo', '-arch', 'tms6747', '-c', $s, '-o', ($s -replace '\.c$', '.obj'))
        if ($b.code -ne 0) { $why += "c90 $s`: exit $($b.code)`n$($b.text)" }
    }
    $b = Invoke-Exe (Join-Path $Bin 'asm6x.exe') @('intvec.asm', '-o', 'intvec.obj')
    if ($b.code -ne 0) { $why += "asm6x intvec.asm: exit $($b.code)`n$($b.text)" }
    if ($why.Count) { Write-Host "FAIL the objects`n  $($why -join "`n  ")"; Write-Host "notes: no case run (work folder $work)"; exit 1 }

    # both: 2 names and 4 sections
    $why = @()
    $l = Invoke-Link 'abc.cmd' @('main.obj', 'intvec.obj') 'abc.out'
    $said = Get-Said $l.text
    if ($l.code -ne 0) { $why += "the link: exit $($l.code)" }
    if ($said.Count -ne 2) { $why += "$($said.Count) lines, 2 wanted" }
    if ($said -notcontains "$names - listed in abc.map") { $why += "no note '$names - listed in abc.map'" }
    $sec = @($said | Where-Object { $_ -match '^lnk6x: note: 4 sections not in abc\.cmd were put beside those it places \((.*)\) - listed in abc\.map$' })
    if ($sec.Count -ne 1) { $why += 'no note of 4 sections not in abc.cmd, listed in abc.map' }
    else {
        $shown = @($sec[0] -replace '^.*\(|\).*$', '' -split ', ')
        if (Compare-Object $shown $four) { $why += "the sections named are $($shown -join ' '), not $($four -join ' ')" }
    }
    $why += @(Test-Short $said)
    $map = Get-Map 'abc.map'
    if ($map -match "(?<!\r)\n") { $why += 'the map has a line that does not end in CR LF' }
    $at = $map.IndexOf('NAMES MATCHED WITHOUT THEIR LEADING UNDERSCORE')
    if ($at -lt 0 -or $at -lt $map.IndexOf('GLOBAL SYMBOLS: SORTED BY Symbol Address')) { $why += "the map has no list of the names matched after its symbols" }
    if ($map -notmatch '(?m)^_GPIO_ISR +GPIO_ISR +main\.obj\r?$') { $why += "the map does not list _GPIO_ISR, GPIO_ISR, main.obj" }
    if ($map -notmatch '(?m)^intcVectorTable +_intcVectorTable +intvec\.obj\r?$') { $why += "the map does not list intcVectorTable, _intcVectorTable, intvec.obj" }
    if ($map -notmatch '(?m)^\[2 names\]\r?$') { $why += 'the map does not count [2 names]' }
    if ($map.IndexOf('SECTIONS THE COMMAND FILE DOES NOT PLACE') -lt $at) { $why += "the map has no list of the sections after the names" }
    foreach ($s in $four) { $why += @(Test-Row $map $s 'SHAREDRAM' "beside $($beside[$s])") }
    if ($map -notmatch '(?m)^\[4 sections\]\r?$') { $why += 'the map does not count [4 sections]' }
    if ($l.code -eq 0) {
        $r = Invoke-Exe (Join-Path $Bin 'sim6747.exe') @('--run', 'abc.out')
        if ($r.text -ne 'ticks 3 two, off by 0' -or $r.code -ne 3) { $why += "the program printed '$($r.text)' and returned $($r.code), wanted 'ticks 3 two, off by 0' and 3" }
    }
    $results += Close-Case 'both' $why

    # no-map: the same link, its map in a folder that is not there
    $why = @()
    $l = Invoke-Link 'abc.cmd' @('main.obj', 'intvec.obj') 'nomap.out' @('-m', 'not-there\nomap.map')
    $said = Get-Said $l.text
    if ($l.code -ne 0) { $why += "the link: exit $($l.code)" }
    if ($said.Count -ne 3) { $why += "$($said.Count) lines, 3 wanted" }
    if ($said -notcontains 'lnk6x: warning: the map not-there\nomap.map cannot be written') { $why += 'no warning that the map cannot be written' }
    if ($said -notcontains $names) { $why += "no note '$names' and no more" }
    if (-not ($said | Where-Object { $_ -match '^lnk6x: note: 4 sections not in abc\.cmd were put beside those it places \([^)]*\)$' })) { $why += 'no note of 4 sections that ends with them' }
    if ($l.text -match 'listed in') { $why += '"listed in", where no map is written' }
    $why += @(Test-Short $said)
    $results += Close-Case 'no-map' $why

    # more: .stack left out too, longer file names
    $why = @()
    $l = Invoke-Link 'board-of-1999.cmd' @('main.obj', 'intvec.obj') 'gpio-interrupt.out'
    $said = Get-Said $l.text
    if ($l.code -ne 0) { $why += "the link: exit $($l.code)" }
    if ($said.Count -ne 2) { $why += "$($said.Count) lines, 2 wanted" }
    if ($said -notcontains "$names - listed in gpio-interrupt.map") { $why += "no note '$names - listed in gpio-interrupt.map'" }
    $m = [regex]::Match($l.text, '(?m)^lnk6x: note: 5 sections not in board-of-1999\.cmd were put beside those it places \(((?:\.[\w.]+, )*\.[\w.]+) and (\d) more\) - listed in gpio-interrupt\.map\r?$')
    if (-not $m.Success) { $why += 'no note of 5 sections with "and N more"' }
    elseif (@($m.Groups[1].Value -split ', ').Count + [int]$m.Groups[2].Value -ne 5) { $why += "the sections named and the 'more' are not 5: $($m.Value)" }
    $why += @(Test-Short $said)
    $map = Get-Map 'gpio-interrupt.map'
    foreach ($s in $four) { $why += @(Test-Row $map $s 'SHAREDRAM' "beside $($beside[$s])") }
    $why += @(Test-Row $map '.stack' 'SHAREDRAM' 'beside .bss, made by the linker')
    if ($map -notmatch '(?m)^\[5 sections\]\r?$') { $why += 'the map does not count [5 sections]' }
    if ($l.code -eq 0) {
        $r = Invoke-Exe (Join-Path $Bin 'sim6747.exe') @('--run', 'gpio-interrupt.out')
        if ($r.text -ne 'ticks 3 two, off by 0' -or $r.code -ne 3) { $why += "the program printed '$($r.text)' and returned $($r.code), wanted 'ticks 3 two, off by 0' and 3" }
    }
    $results += Close-Case 'more' $why

    # warning: .const left out - it and .c6xabi.exidx have no relative
    $why = @()
    $l = Invoke-Link 'nc.cmd' @('main.obj', 'intvec.obj') 'nc.out'
    $said = Get-Said $l.text
    if ($l.code -ne 0) { $why += "the link: exit $($l.code)" }
    if ($said.Count -ne 4) { $why += "$($said.Count) lines, 4 wanted" }
    foreach ($s in '.const', '.c6xabi.exidx') {
        $e = [regex]::Escape($s)
        if (-not ($said | Where-Object { $_ -match "^lnk6x: warning: $e is not in nc\.cmd's SECTIONS - it is put at 0x[0-9a-f]{8} in VECS, the first range with room for it; name it there \($e > RANGE\) to say where it goes$" })) { $why += "no warning for $s, as 1.6 wrote it" }
    }
    if ($said -notcontains "$names - listed in nc.map") { $why += "no note '$names - listed in nc.map'" }
    $sec = @($said | Where-Object { $_ -match '^lnk6x: note: 3 sections not in nc\.cmd were put beside those it places \((.*)\) - listed in nc\.map$' })
    if ($sec.Count -ne 1) { $why += 'no note of 3 sections not in nc.cmd' }
    elseif (Compare-Object @($sec[0] -replace '^.*\(|\).*$', '' -split ', ') @('.rodata', '.neardata', '.data')) { $why += "the note does not name .rodata, .neardata and .data: $($sec[0])" }
    $why += @(Test-Short $said)
    $map = Get-Map 'nc.map'
    foreach ($s in '.rodata', '.neardata', '.data') { $why += @(Test-Row $map $s 'SHAREDRAM' 'beside .bss') }
    foreach ($s in '.const', '.c6xabi.exidx') { $why += @(Test-Row $map $s 'VECS' 'the first range with room') }
    if ($map -notmatch '(?m)^\[5 sections\]\r?$') { $why += 'the map does not count [5 sections]' }
    $results += Close-Case 'warning' $why

    # quiet: nothing done by the linker itself, nothing said and nothing listed
    $why = @()
    $l = Invoke-Link 'all.cmd' @('plain.obj') 'plain.out'
    if ($l.code -ne 0 -or $l.text) { $why += "the link: exit $($l.code), and it said:`n$($l.text)" }
    $map = Get-Map 'plain.map'
    if ($map -match 'NAMES MATCHED|SECTIONS THE COMMAND FILE') { $why += 'the map has a list, where the link did nothing by itself' }
    if ($map -notmatch '\[\d+ symbols\]\r?\n$') { $why += 'the map does not end with its count of symbols' }
    if ($l.code -eq 0) {
        $r = Invoke-Exe (Join-Path $Bin 'sim6747.exe') @('--run', 'plain.out')
        if ($r.text -ne 'plain' -or $r.code -ne 2) { $why += "the program printed '$($r.text)' and returned $($r.code), wanted 'plain' and 2" }
    }
    $results += Close-Case 'quiet' $why

    # refused: the names are said before the refusal, and the refused map lists them
    $why = @()
    $l = Invoke-Link 'abc.cmd' @('gone.obj', 'intvec.obj') 'gone.out'
    $said = Get-Said $l.text
    if ($l.code -ne 1 -or $l.text -notmatch 'unresolved symbol: gone') { $why += "not refused for gone: exit $($l.code)`n$($l.text)" }
    if ($said[0] -ne "$names - listed in gone.map") { $why += "the first line is not '$names - listed in gone.map': $($said[0])" }
    if ($l.text -match 'sections not in') { $why += 'a note on the sections of a refused link' }
    $map = Get-Map 'gone.map'
    if ($map -notmatch 'NOT WRITTEN, the link was refused') { $why += 'the map does not say the link was refused' }
    if ($map -notmatch '(?m)^_GPIO_ISR +GPIO_ISR +gone\.obj\r?$' -or $map -notmatch '(?m)^intcVectorTable +_intcVectorTable +intvec\.obj\r?$') { $why += 'the refused map does not list the two names' }
    if ($map -match "(?<!\r)\n") { $why += 'the refused map has a line that does not end in CR LF' }
    $results += Close-Case 'refused' $why
} finally { Pop-Location }
$failed = @($results | Where-Object { $_ }).Count
if ($failed) { Write-Host "notes: $failed of $($results.Count) failed (work folder $work)"; exit 1 }
Remove-Item $work -Recurse -Force
Write-Host "notes: $($results.Count) of $($results.Count) as expected"
exit 0
