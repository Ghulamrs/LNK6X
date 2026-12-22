<#
  forms.ps1 - the command-file forms and options of lnk6x 1.16 (Part 3 of the review of 2026-12-21).

    .\forms.ps1 [-Bin <toolchain folder>]

  One small program - C's main, and assembly with sections of its own (.text:hota, .text:hotb, .mover,
  .text:keepme, .tabdata, .zeros) - is linked by a command file per case, the image read (elf.ps1), and where it
  is a program run by sim6747: it prints "forms 11 14 17 3 0 42". What each form does was measured on TI's
  lnk6x 8.2.2, 8.3.13 and 8.5.0 (docs\reviews\fable-2026-12-20-21\lnk6x-part3-done.md):
    group      GROUP { }: its members one after another, in the order written
    inputs     { file(section) *(section) lib<member>(section) }: an output section of another name
    table      load = , run = , table(BINIT), LOAD_START/RUN_START/SIZE: the startup code copies it (copy_in)
    place      > 0xADDRESS, (HIGH), align(), palign(), . += n with fill =
    memfill    MEMORY's fill = : what is left of the range is filled
    split      >> A | B: the section in pieces; > A | B: the first range it fits
    union      UNION: its members run at one address
    noinit     type = NOINIT: no record of it in .cinit
    lzss, off, zero-off, retain, xml, ccs     --cinit_compression, --zero_init, --retain, --xml_link_info, CCS's three
    refused    PAGE 1, retain in SECTIONS, two sections bound to one address, --trampolines=off out of reach:
               each refused by name
    entry      two SECTIONS blocks; .text:_c_int00 and ".text: other" (a space after the colon) at addresses of
               their own, the rest at an address in the second block: the map's addresses and the entry point
  -Bin (c90, asm6x, lnk6x, sim6747, lib\tms6747) defaults to GRIDEd\x64\Release.
  Exit code 0 when every case passes. The work folder (%TEMP%\lnk6x-forms-<pid>) is removed then.
#>
param([string]$Bin = "")
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $here '..\..\..\..')).Path
if (-not $Bin) { $Bin = (Resolve-Path (Join-Path $repo 'GRIDEd\x64\Release')).Path }
. (Join-Path $here 'elf.ps1')
$lib = Join-Path $Bin 'lib\tms6747'
$work = Join-Path $env:TEMP "lnk6x-forms-$PID"
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory $work | Out-Null

function Invoke-Exe($exe, [string[]]$a) {
    $ErrorActionPreference = 'Continue'
    $o = & (Join-Path $Bin $exe) @a 2>&1 | ForEach-Object { "$_" } | Out-String
    return @{ code = $LASTEXITCODE; text = $o.Trim() }
}
function Put($name, [string[]]$lines) { [IO.File]::WriteAllText((Join-Path $work $name), ($lines -join "`r`n") + "`r`n") }
function Sec($image, [string]$name) { $image.secs | Where-Object { $_.name -eq $name -and $_.size } | Select-Object -First 1 }
function Sym($image, [string]$name) { $s = Get-SymAddr $image $name; if ($s) { [uint32]$s.value } else { $null } }
function In-Sec($image, [string]$sym, [string]$sec) {
    $a = Sym $image $sym; $s = Sec $image $sec
    ($null -ne $a) -and $s -and $a -ge $s.addr -and $a -lt $s.addr + $s.size
}
function Hex($v) { '{0:x8}' -f $v }

Put 'parts.asm' @("`t.global hota", "`t.global hotb", "`t.global mover", "`t.global tab1", "`t.global zeros", "`t.global keepme",
    "`t.sect `".text:hota`"", "hota:`tADD .L1 A4,10,A4", "`tBNOP .S2 B3,5",
    "`t.sect `".text:hotb`"", "hotb:`tADD .L1 A4,12,A4", "`tBNOP .S2 B3,5",
    "`t.sect `".mover`"", "mover:`tADD .L1 A4,14,A4", "`tBNOP .S2 B3,5",
    "`t.sect `".text:keepme`"", "keepme:`tBNOP .S2 B3,5",
    "`t.sect `".tabdata`"", "`t.align 4", "tab1:`t.word 1,2,3,4",
    "zeros:`t.usect `".zeros`",32,4")
Put 'main.c' @('#include <stdio.h>', 'extern int hota(int), hotb(int), mover(int);', 'extern int tab1[4], zeros[8];',
    'int filled[40] = { 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 42 };',
    'int main(void) { printf("forms %d %d %d %d %d %d\n", hota(1), hotb(2), mover(3), tab1[2], zeros[3], filled[24]); return 0; }')
$expected = 'forms 11 14 17 3 0 42'
# the entry case: no runtime, its own _c_int00
Put 'boot.asm' @("`t.global _c_int00", "`t.global other", "`t.global rest", "`t.global word0",
    "`t.sect `".text:_c_int00`"", "_c_int00:`tMVKL other,A0", "`tMVKL rest,A1", "`tMVKL word0,A2", "`tBNOP .S2 B3,5",
    "`t.sect `".text:other`"", "other:`tBNOP .S2 B3,5",
    "`t.text", "rest:`tBNOP .S2 B3,5",
    "`t.bss word0,4,4")
Put 'entry.cmd' @('MEMORY', '{', '    STACK : origin = 0xC0000000, length = 0x01000000', '    RAM   : origin = 0xC1000000, length = 0x03000000', '}',
    '-e _c_int00', 'SECTIONS {', '   .text:_c_int00           > 0x0c1000000', '   .text: other             > 0x0c1000400', '}', '',
    'SECTIONS {', '   .text           > 0x0c1001000', '   .bss            > 0x0c1002000', '}')

# a case's command file: its own lines first, then every section it did not name
function Put-Cmd($name, [string[]]$memory, [string[]]$sections) {
    $rest = '.text > DDR', '.const > DDR', '.switch > DDR', '.cinit > DDR', '.init_array > DDR', '.neardata > L2', '.rodata > L2', '.bss > L2',
            '.data > DDR', '.far > DDR', '.fardata > DDR', '.cio > L2', '.stack > L2', '.sysmem > SH', '.args > SH', '.c6xabi.exidx > DDR',
            '.c6xabi.extab > DDR', '.mover > DDR', '.tabdata > DDR', '.zeros > L2'
    $own = $sections -join ' '
    $rest = $rest | Where-Object { $own -notmatch ('(^|[\s{(])' + [regex]::Escape(($_ -split ' ')[0]) + '($|[\s:,)}])') }
    Put "$name.cmd" (@('--rom_model', '--stack_size=0x1000', '--heap_size=0x1000', 'MEMORY', '{',
        '    L2  : origin = 0x11800000, length = 0x00020000', '    SH  : origin = 0x80000000, length = 0x00010000',
        '    DDR : origin = 0xC0000000, length = 0x01000000') + $memory + @('}', 'SECTIONS', '{') + ($sections | ForEach-Object { "    $_" }) +
        ($rest | ForEach-Object { "    $_" }) + @('}'))
}

# name; memory: more MEMORY lines; sec: SECTIONS lines; opt: options; run: is it run; check: what is wrong, as strings ($i the image, $t what lnk6x said, $m the map)
$cases = @(
    @{ name = 'group'; sec = @('GROUP : { .mover .tabdata .text:hotb } > SH'); run = $true; check = {
        $a = Sec $i '.mover'; $b = Sec $i '.tabdata'; $c = Sec $i '.text:hotb'
        if (-not ($a -and $b -and $c)) { 'a member of the group is missing' }
        elseif ($a.addr -lt 0x80000000L -or $a.addr -ge 0x80010000L -or $b.addr -ne $a.addr + 0x20 -or $c.addr -ne $a.addr + 0x40) { "the members at $(Hex $a.addr) $(Hex $b.addr) $(Hex $c.addr)" } } },
    @{ name = 'inputs'; sec = @('.pick : { parts.obj(.text:hotb) *(.mover) rts6x.lib<memcpy.obj>(.text) } > SH'); run = $true; check = {
        foreach ($n in 'hotb', 'mover', 'memcpy') { if (-not (In-Sec $i $n '.pick')) { "$n is not in .pick" } }
        if (Sec $i '.mover') { '.mover is an output section still' }
        if (((Sec $i '.pick').addr -shr 16) -ne 0x8000) { '.pick is not in SH' } } },
    @{ name = 'table'; sec = @('.mover : load = DDR, run = SH, table(BINIT), LOAD_START(mv_load), RUN_START(mv_run), SIZE(mv_size)', '.binit > DDR'); run = $true; check = {
        if (((Sym $i 'mover') -shr 16) -ne 0x8000) { "mover runs at $(Hex (Sym $i 'mover'))" }
        if ((Sym $i 'mv_run') -ne (Sym $i 'mover') -or (Sym $i 'mv_size') -ne 0x20 -or (Sym $i 'mv_load') -lt 0xC0000000L) { "mv_load $(Hex (Sym $i 'mv_load')), mv_run $(Hex (Sym $i 'mv_run')), mv_size $(Hex (Sym $i 'mv_size'))" }
        if (-not (Sec $i '.binit')) { 'no .binit' }
        if ($m -notmatch 'binit @ .* records: 1') { 'the map has no copy table' } } },
    @{ name = 'place'; sec = @('.text:hota > 0xC0800000', '.text:hotb > DDR (HIGH)', '.mover : align(256) > SH', '.tabdata : palign(64) > SH',
                               '.gap : { . += 0x40; } > SH, fill = 0x11223344'); run = $true; check = {
        if ((Sec $i '.text:hota').addr -ne 0xC0800000L) { ".text:hota at $(Hex (Sec $i '.text:hota').addr)" }
        $h = Sec $i '.text:hotb'; if ([uint64]$h.addr + $h.size -ne 0xC1000000L) { ".text:hotb at $(Hex $h.addr) is not at the top of DDR" }
        if ((Sec $i '.mover').addr % 256) { '.mover is not on 256' }
        if ((Sec $i '.tabdata').size -ne 64) { ".tabdata is $((Sec $i '.tabdata').size) bytes, not padded to 64" }
        $g = Sec $i '.gap'
        if (-not $g -or $g.size -ne 0x40) { '.gap is not 0x40 bytes' }
        elseif ((Get-SecBytes $i $g)[0..3] -join ' ' -ne '68 51 34 17') { ".gap is filled with $((Get-SecBytes $i $g)[0..3] -join ' ')" } } },
    @{ name = 'memfill'; memory = @('    PAD : origin = 0x80010000, length = 0x00000100, fill = 0xCAFE'); sec = @('.tabdata > PAD'); run = $true; check = {
        $f = $i.secs | Where-Object { $_.name -like '$fill*' -and $_.size } | Select-Object -First 1
        if (-not $f) { 'no $fill section' }
        elseif ($f.addr -ne 0x80010010L -or $f.size -ne 0xF0) { "the fill at $(Hex $f.addr), $($f.size) bytes" }
        elseif ((Get-SecBytes $i $f)[0..3] -join ' ' -ne '254 202 0 0') { "filled with $((Get-SecBytes $i $f)[0..3] -join ' ')" } } },
    @{ name = 'split'; memory = @('    TINY : origin = 0x11820000, length = 0x00000400', '    NIL  : origin = 0x11820400, length = 0x00000008');
       sec = @('.text >> TINY | DDR', '.mover > NIL | SH'); run = $true; check = {
        $a = Sec $i '.text.1'; $b = Sec $i '.text.2'
        if (-not ($a -and $b)) { '.text is not in two pieces' }
        elseif ($a.addr -ne 0x11820000L -or $a.size -gt 0x400 -or $b.addr -lt 0xC0000000L) { "the pieces at $(Hex $a.addr) and $(Hex $b.addr)" }
        if (((Sec $i '.mover').addr -shr 16) -ne 0x8000) { ".mover at $(Hex (Sec $i '.mover').addr), not in SH" } } },
    @{ name = 'union'; sec = @('UNION : run = SH { .mover : load = DDR  .tabdata : load = DDR }'); run = $false; check = {
        if (((Sec $i '.mover').addr -shr 16) -ne 0x8000 -or (Sec $i '.tabdata').addr -ne (Sec $i '.mover').addr) { "the members run at $(Hex (Sec $i '.mover').addr) and $(Hex (Sec $i '.tabdata').addr)" } } },
    @{ name = 'noinit'; sec = @('.zeros : type = NOINIT > L2'); run = $true; check = {
        if ($m -match '\(\.cinit\.\.zeros\.load\)') { '.zeros has a record in .cinit' } } },
    @{ name = 'plain'; sec = @(); run = $true; check = {
        if ($m -notmatch '\(\.cinit\.\.zeros\.load\)') { '.zeros has no record in .cinit' }
        if (Sym $i 'keepme') { 'keepme, which nothing uses, is kept' } } },
    @{ name = 'lzss'; sec = @(); opt = @('--cinit_compression=lzss'); run = $true; check = {
        if ($m -notmatch 'compression = lzss') { 'the map names no lzss image' }
        if (-not (Sym $i '__TI_decompress_lzss')) { 'no __TI_decompress_lzss' } } },
    @{ name = 'off'; sec = @(); opt = @('--cinit_compression=off'); run = $true; check = {
        if ($m -match 'compression = (rle|lzss)') { 'an image is compressed' } } },
    @{ name = 'zero-off'; sec = @(); opt = @('--zero_init=off'); run = $true; check = {
        if ($m -match '\(\.cinit\.\.zeros\.load\)') { '.zeros has a record in .cinit' } } },
    @{ name = 'retain'; sec = @(); opt = @('--retain=keepme'); run = $true; check = { if (-not (Sym $i 'keepme')) { 'keepme is not kept' } } },
    @{ name = 'xml'; sec = @(); opt = @('--xml_link_info=xml.xml'); run = $true; check = {
        $x = if (Test-Path 'xml.xml') { [IO.File]::ReadAllText((Join-Path $work 'xml.xml')) } else { '' }
        if ($x -notmatch '^<\?xml' -or $x -notmatch '<link_info>' -or $x -notmatch '<name>\.mover</name>') { 'xml.xml is not the link information' } } },
    @{ name = 'ccs'; sec = @(); opt = @('--reread_libs', '--warn_sections', '--display_error_number', '--unused_section_elimination=on', '--trampolines=on'); run = $true;
       check = { if ($t) { "lnk6x said: $t" } } },
    @{ name = 'refused-page'; memory = @('  PAGE 1:', '    DATA1 : origin = 0x00000000, length = 0x00001000'); sec = @(); refused = 'PAGE 1' },
    @{ name = 'refused-retain'; sec = @('.mover > SH, retain'); refused = 'bad section property: "retain"' },
    @{ name = 'refused-overlap'; sec = @('.mover > 0x80000000', '.tabdata > 0x80000000'); refused = 'overlaps with "\.(mover|tabdata)"' },
    @{ name = 'refused-reach'; sec = @('.text:hota > L2'); opt = @('--trampolines=off'); refused = 'wants a trampoline' }
)

$failed = 0; $count = 0
Push-Location $work
try {
    $b = Invoke-Exe 'c90.exe' @('-nologo', '-arch', 'tms6747', '-c', 'main.c', '-o', 'main.obj')
    if ($b.code -ne 0) { throw "c90: $($b.text)" }
    foreach ($a in 'parts', 'boot') {
        $b = Invoke-Exe 'asm6x.exe' @("$a.asm", '-o', "$a.obj")
        if ($b.code -ne 0) { throw "asm6x: $($b.text)" }
    }
    foreach ($c in $cases) {
        $count++; $why = @(); $n = $c.name
        $memory = @(); if ($c.memory) { $memory = $c.memory }
        $opt = @(); if ($c.opt) { $opt = $c.opt }
        Put-Cmd $n $memory $c.sec
        $l = Invoke-Exe 'lnk6x.exe' (@('-mv6740', '--abi=eabi', '-i', $lib, "$n.cmd", 'main.obj', 'parts.obj', '-l', 'rts6x.lib') + $opt + @('-m', "$n.map", '-o', "$n.out"))
        if ($c.refused) {
            if ($l.code -eq 0) { $why += 'linked, not refused' }
            elseif ($l.text -notmatch $c.refused) { $why += "refused, but not by name: $($l.text)" }
        } elseif ($l.code -ne 0) { $why += "lnk6x $($l.code): $($l.text)" }
        else {
            $i = Read-Elf (Join-Path $work "$n.out"); $t = $l.text; $m = [IO.File]::ReadAllText((Join-Path $work "$n.map"))
            $why += @(& $c.check)
            if ($c.run) {
                $r = Invoke-Exe 'sim6747.exe' @('--run', "$n.out")
                if ($r.text -ne $expected) { $why += "the program printed '$($r.text)'" }
            }
        }
        if ($why.Count) { $failed++; Write-Host "FAIL $n`n  $($why -join "`n  ")" } else { Write-Host "ok   $n" }
    }

    # entry: two SECTIONS blocks, the reset code at its own address
    $count++; $why = @()
    $l = Invoke-Exe 'lnk6x.exe' @('entry.cmd', 'boot.obj', '-m', 'entry.map', '-o', 'entry.out')
    if ($l.code -ne 0) { $why += "lnk6x $($l.code): $($l.text)" }
    else {
        $i = Read-Elf (Join-Path $work 'entry.out'); $m = [IO.File]::ReadAllText((Join-Path $work 'entry.map'))
        $want = @{ '.text:_c_int00' = 0xC1000000L; '.text:other' = 0xC1000400L; '.text' = 0xC1001000L; '.bss' = 0xC1002000L }
        foreach ($k in $want.Keys) {
            $s = Sec $i $k
            if (-not $s) { $why += "no $k" } elseif ($s.addr -ne $want[$k]) { $why += "$k at $(Hex $s.addr), wanted $(Hex $want[$k])" }
            if ($m -notmatch ('(?m)^' + [regex]::Escape($k) + '\s+(\*\s+)?0\s+' + (Hex $want[$k]) + '\s')) { $why += "the map has not $k at $(Hex $want[$k])" }
        }
        if ([BitConverter]::ToUInt32($i.bytes, 0x18) -ne 0xC1000000L) { $why += "the entry point is $(Hex ([BitConverter]::ToUInt32($i.bytes, 0x18)))" }
        if ($m -notmatch 'ENTRY POINT SYMBOL: "_c_int00"\s+address: c1000000') { $why += 'the map''s entry point is not _c_int00 at c1000000' }
        if ($l.text -notmatch 'lnk6x: note: .*"\.text: other" is read as the subsection \.text:other') { $why += "no note on the space after the colon: $($l.text)" }
    }
    if ($why.Count) { $failed++; Write-Host "FAIL entry`n  $($why -join "`n  ")" } else { Write-Host "ok   entry" }
} finally { Pop-Location }
if ($failed) { Write-Host "forms: $failed of $count failed (work folder $work)"; exit 1 }
Remove-Item $work -Recurse -Force
Write-Host "forms: $count of $count as expected"
exit 0
