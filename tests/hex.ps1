<#
  hex.ps1 - lnk6x --hex writes the program as Intel HEX beside the .out, as TI's hex6x writes it (lnk6x 1.16).

    .\hex.ps1 [-Bin <toolchain folder>] [-Hex6x <TI's hex6x.exe>]

  align-main.c (c90, asm6x) and align-8.2.2.obj are linked twice with GRIDE's own C6747 command file and --hex:
  as it is, and with .const loaded in a FLASH range and run from RAM. For each, the .hex beside the .out must be
    - named <out>_XXXX-XXXX.hex by its own CRC-32, the stale one of a build before removed and other files kept;
    - well formed: every record's checksum right, data records of 32 bytes at most, none across a 64 KB
      boundary, an extended linear address record (04) exactly where the upper 16 bits change, no other kind,
      and :00000001FF last; upper-case digits and CRLF lines;
    - the image: every loaded section of the .out (SHF_ALLOC, not NOBITS, not empty), in load-address order,
      each beginning its own records, at its LOAD address - .const at FLASH in the second link - byte for byte;
    - and, where TI's hex6x is installed, the very file `hex6x -i -memwidth 8 -romwidth 8` writes for that .out.
  -Hex6x defaults to C:\ti\ccsv7\tools\compiler\ti-cgt-c6000_8.2.2\bin\hex6x.exe; without it that third check is
  said and skipped. -Bin defaults to GRIDEd\x64\Release. Exit code 0 when both links pass. The work folder is the
  run's own (%TEMP%\lnk6x-hex-<pid>), removed when both pass.
#>
param([string]$Bin = "", [string]$Hex6x = "C:\ti\ccsv7\tools\compiler\ti-cgt-c6000_8.2.2\bin\hex6x.exe")
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here 'elf.ps1')
$repo = (Resolve-Path (Join-Path $here '..\..\..\..')).Path
if (-not $Bin) { $Bin = (Resolve-Path (Join-Path $repo 'GRIDEd\x64\Release')).Path }
$lib = Join-Path $Bin 'lib\tms6747'
$work = Join-Path $env:TEMP "lnk6x-hex-$PID"
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory $work | Out-Null

# GRIDE's own C6747 command file, from toolchain.json, and the same with a FLASH range that .const is loaded in
$tc = Get-Content (Join-Path $repo 'common\toolchain.json') -Raw
if ($tc -notmatch '(?s)"ti-link"\s*:\s*\{.*?"lines"\s*:\s*(\[.*?\])') { throw 'toolchain.json has no ti-link command file' }
$lines = @($Matches[1] | ConvertFrom-Json | ForEach-Object { $_ })    # Windows PowerShell hands the array on as one object
$lines | Set-Content -Encoding ASCII (Join-Path $work 'plain.cmd')
$flash = foreach ($l in $lines) {
    if ($l -match '^\s*RAM\s*:') { $l; '    FLASH : origin = 0x60000000, length = 0x01000000' }
    elseif ($l -match '^\s*\.const\s*>') { '    .const : load = FLASH, run = RAM' }
    else { $l }
}
$flash | Set-Content -Encoding ASCII (Join-Path $work 'flash.cmd')

function Invoke-Tool($tool, [string[]]$a) {
    $ErrorActionPreference = 'Continue'      # a tool's stderr is its message, not the script's error
    $o = & (Join-Path $Bin "$tool.exe") @a 2>&1 | ForEach-Object { "$_" } | Out-String
    return @{ code = $LASTEXITCODE; text = $o.Trim() }
}

# the .out's loaded sections, each at its load address (the loaded segment that carries its bytes), in load order
function Get-LoadedSections($elf) {
    $b = $elf.bytes
    $phoff = [BitConverter]::ToUInt32($b, 0x1C); $phes = [BitConverter]::ToUInt16($b, 0x2A); $phnum = [BitConverter]::ToUInt16($b, 0x2C)
    $segs = for ($i = 0; $i -lt $phnum; $i++) {
        $p = $phoff + $i * $phes
        [pscustomobject]@{ type = [BitConverter]::ToUInt32($b, $p); off = [BitConverter]::ToUInt32($b, $p + 4)
            paddr = [BitConverter]::ToUInt32($b, $p + 12); filesz = [BitConverter]::ToUInt32($b, $p + 16) }
    }
    $out = foreach ($s in $elf.secs | Where-Object { ($_.flags -band 2) -and $_.type -ne 8 -and $_.size }) {
        $load = [uint32]$s.addr
        $g = $segs | Where-Object { $_.type -eq 1 -and $s.off -ge $_.off -and $s.off + $s.size -le $_.off + $_.filesz } | Select-Object -First 1
        if ($g) { $load = [uint32]($g.paddr + ($s.off - $g.off)) }
        [pscustomobject]@{ name = $s.name; load = $load; run = [uint32]$s.addr; off = [int]$s.off; size = [int]$s.size; idx = $s.idx }
    }
    @($out | Sort-Object load, idx)
}

# what is wrong with the .hex against the .out, or nothing
function Test-Hex([string]$hexPath, $elf) {
    $why = @()
    $raw = [IO.File]::ReadAllText($hexPath)
    if ($raw -match '[^\r]\n' -or -not $raw.EndsWith("`r`n")) { $why += 'its lines do not all end in CRLF' }
    $recs = @($raw -split "`r`n" | Where-Object { $_ -ne '' })
    $upper = -1; $data = @()
    for ($k = 0; $k -lt $recs.Count; $k++) {
        $r = $recs[$k]
        if ($r -cnotmatch '^:([0-9A-F]{2})+$') { $why += "record $($k + 1) is not upper-case hexadecimal: $r"; break }
        $bytes = for ($i = 1; $i -lt $r.Length; $i += 2) { [Convert]::ToByte($r.Substring($i, 2), 16) }
        $n = $bytes[0]
        if ($bytes.Count -ne $n + 5) { $why += "record $($k + 1) has the wrong length"; break }
        $sum = 0; foreach ($x in $bytes) { $sum += $x }
        if ($sum % 256) { $why += "record $($k + 1) has a wrong checksum"; break }
        $addr = $bytes[1] * 256 + $bytes[2]; $type = $bytes[3]
        if ($type -eq 4) {
            $u = $bytes[4] * 256 + $bytes[5]
            if ($u -eq $upper) { $why += "record $($k + 1) repeats the extended address $('{0:X4}' -f $u)" }
            $upper = $u
        } elseif ($type -eq 0) {
            if ($upper -lt 0) { $why += 'a data record comes before any extended address'; break }
            if ($n -gt 32) { $why += "record $($k + 1) holds $n bytes" }
            if ($addr + $n -gt 0x10000) { $why += "record $($k + 1) crosses a 64 KB boundary" }
            $data += [pscustomobject]@{ at = [uint32]($upper * 65536 + $addr); bytes = [byte[]]$bytes[4..(3 + $n)] }
        } elseif ($type -eq 1) {
            if ($k -ne $recs.Count - 1 -or $r -ne ':00000001FF') { $why += 'the end of file record is not :00000001FF, last' }
        } else { $why += "record $($k + 1) is of type $type" }
    }
    # a section's records begin at its load address and follow one another; an address record only where needed
    $secs = Get-LoadedSections $elf
    $d = 0
    foreach ($s in $secs) {
        $at = $s.load; $left = $s.size; $from = $s.off
        while ($left -gt 0) {
            if ($d -ge $data.Count) { $why += "$($s.name) is not all in the .hex"; break }
            $want = [Math]::Min(32, [Math]::Min($left, 0x10000 - ($at -band 0xFFFF)))
            $rec = $data[$d]
            if ($rec.at -ne $at -or $rec.bytes.Count -ne $want) {
                $why += ('{0}: a record of {1} at {2:X8} where {3} at {4:X8} were expected' -f $s.name, $rec.bytes.Count, $rec.at, $want, $at); break
            }
            for ($i = 0; $i -lt $want; $i++) {
                if ($rec.bytes[$i] -ne $elf.bytes[$from + $i]) { $why += ('{0}: the byte at {1:X8} is not the .out''s' -f $s.name, ($at + $i)); break }
            }
            $at += $want; $from += $want; $left -= $want; $d++
        }
    }
    if ($d -lt $data.Count) { $why += "the .hex has $($data.Count - $d) records past the .out's sections" }
    , $why
}

$failed = $false
$haveTi = Test-Path $Hex6x
if (-not $haveTi) { "TI's hex6x is not at $Hex6x - the comparison with it is skipped" }
Push-Location $work
try {
    $r = Invoke-Tool 'c90' @('-arch', 'tms6747', '-S', (Join-Path $here 'align-main.c'), '-o', 'main.s', '-nologo')
    if ($r.code -ne 0) { throw "c90: $($r.text)" }
    $r = Invoke-Tool 'asm6x' @('main.s', '-o', 'main.obj')
    if ($r.code -ne 0) { throw "asm6x: $($r.text)" }
    $pass = 0
    foreach ($n in 'plain', 'flash') {
        $why = @()
        Set-Content "${n}_0000-0000.hex" 'a stale image, from a build before'
        Set-Content "${n}_notes.hex" 'not an image of the link'
        $r = Invoke-Tool 'lnk6x' @('-mv6740', '--abi=eabi', '-i', $lib, "$n.cmd", 'main.obj', (Join-Path $here 'align-8.2.2.obj'), '-l', 'rts6x.lib', '--map', '--hex', '-o', "$n.out")
        if ($r.code -ne 0) { $why += "lnk6x $($r.code): $($r.text)" }
        elseif (@(Get-ChildItem -Name "${n}_????-????.hex").Count -ne 1) { $why += "not one ${n}_XXXX-XXXX.hex beside $n.out: " + (@(Get-ChildItem -Name "$n*.hex") -join ', ') }
        else {
            # the name is the file's CRC-32 (IEEE, as zip's), and the stale one of a build before is gone
            $hexName = @(Get-ChildItem -Name "${n}_????-????.hex")[0]
            $crc = [uint32]::MaxValue
            foreach ($x in [IO.File]::ReadAllBytes((Join-Path $work $hexName))) {
                $crc = $crc -bxor $x
                for ($k = 0; $k -lt 8; $k++) { if ($crc -band 1) { $crc = ($crc -shr 1) -bxor 0xEDB88320 } else { $crc = $crc -shr 1 } }
            }
            $crc = $crc -bxor [uint32]::MaxValue
            $want = "{0}_{1:X4}-{2:X4}.hex" -f $n, ($crc -shr 16), ($crc -band 0xFFFF)
            if ($hexName -cne $want) { $why += "$hexName is not named by its CRC-32 ($want)" }
            if (Test-Path "${n}_0000-0000.hex") { $why += "the stale ${n}_0000-0000.hex was left beside it" }
            if (-not (Test-Path "${n}_notes.hex")) { $why += "${n}_notes.hex, no image of the link, was removed" }
            Copy-Item $hexName "$n.hex"
            $elf = Read-Elf (Join-Path $work "$n.out")
            $why += Test-Hex (Join-Path $work "$n.hex") $elf
            if ($n -eq 'flash') {
                $c = Get-LoadedSections $elf | Where-Object { $_.name -eq '.const' }
                if (-not $c -or $c.load -lt 0x60000000 -or $c.load -ge 0x61000000 -or $c.run -lt 0xC1000000) { $why += '.const is not loaded in FLASH and run from RAM - the link did not part them' }
            }
            if ($haveTi) {
                $ErrorActionPreference = 'Continue'
                & $Hex6x -q -i -memwidth 8 -romwidth 8 "$n.out" -o "$n.ti.hex" 2>&1 | Out-Null
                $ErrorActionPreference = 'Stop'
                if (-not (Test-Path "$n.ti.hex")) { $why += "TI's hex6x wrote nothing for $n.out" }
                elseif ([IO.File]::ReadAllText((Join-Path $work "$n.hex")) -cne [IO.File]::ReadAllText((Join-Path $work "$n.ti.hex"))) { $why += "$n.hex is not the file TI's hex6x writes" }
            }
        }
        if ($why.Count -eq 0) { "ok   $n"; $pass++ } else { "FAILED ${n}: " + ($why -join '; ') }
    }
    "hex: $pass of 2 as expected"
    if ($pass -ne 2) { $failed = $true }
} finally { Pop-Location }
if ($failed) { "the work folder is kept: $work"; exit 1 }
Remove-Item $work -Recurse -Force
