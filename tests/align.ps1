<#
  align.ps1 - lnk6x links code that TI's cl6x assembled with the ABI's three markers in it (lnk6x 1.11).

    .\align.ps1 [-Bin <toolchain folder>]

  For each align-<version>.obj (align.asm through cl6x 8.2.2, 8.3.13 and 8.5.0 LTS): align-main.c is compiled by
  c90 and assembled by asm6x, the two are linked with RTS6x, and sim6747 runs the program. For each:
    - the link succeeds and the program prints "align 42 22 8 8 10 6 4";
    - every code section of the object lies in the image on its own sh_addralign, read from the object
      (32 and 128), and its bytes there are the object's;
    - the map counts as many R_C6000_ALIGN, R_C6000_FPHEAD and R_C6000_NOCMP as the object has - the map's
      relocation listing, which --map_relocations asks for (2026-12-18: the map is TI's layout, which has none).
  The object itself is checked first, so a rebuilt one cannot lose a case in silence: it must have all three
  markers, an ALIGN whose offset is its section's size, and two code sections aligned above 32.
  lnk6x 1.10 refused every one of the three: "relocation type 253 is not handled".
  -Bin defaults to GRIDEd\x64\Release. Exit code 0 when all three pass. The work folder is the run's own
  (%TEMP%\lnk6x-align-<pid>), removed when every object passes.
#>
param([string]$Bin = "")
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here 'elf.ps1')
$repo = (Resolve-Path (Join-Path $here '..\..\..\..')).Path
if (-not $Bin) { $Bin = (Resolve-Path (Join-Path $repo 'GRIDEd\x64\Release')).Path }
$lib = Join-Path $Bin 'lib\tms6747'
$work = Join-Path $env:TEMP "lnk6x-align-$PID"
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory $work | Out-Null

# the link command file GRIDE writes for the C6747, from toolchain.json
# (only that array is read: Windows PowerShell's ConvertFrom-Json refuses the whole file, whose keys differ only in case)
$tc = Get-Content (Join-Path $repo 'common\toolchain.json') -Raw
if ($tc -notmatch '(?s)"ti-link"\s*:\s*\{.*?"lines"\s*:\s*(\[.*?\])') { throw 'toolchain.json has no ti-link command file' }
($Matches[1] | ConvertFrom-Json) | Set-Content -Encoding ASCII (Join-Path $work 'ti-link.cmd')

function Invoke-Tool($tool, [string[]]$a) {
    $ErrorActionPreference = 'Continue'      # a tool's stderr is its message, not the script's error
    $o = & (Join-Path $Bin "$tool.exe") @a 2>&1 | ForEach-Object { "$_" } | Out-String
    return @{ code = $LASTEXITCODE; text = $o.Trim() }
}

$markers = @{ 253 = 'R_C6000_ALIGN'; 254 = 'R_C6000_FPHEAD'; 255 = 'R_C6000_NOCMP' }
$types = 253, 254, 255
$expected = 'align 42 22 8 8 10 6 4'

$failed = $false
Push-Location $work
try {
    $r = Invoke-Tool 'c90' @('-arch', 'tms6747', '-S', (Join-Path $here 'align-main.c'), '-o', 'main.s', '-nologo')
    if ($r.code -ne 0) { throw "c90: $($r.text)" }
    $r = Invoke-Tool 'asm6x' @('main.s', '-o', 'main.obj')
    if ($r.code -ne 0) { throw "asm6x: $($r.text)" }

    $pass = 0; $objs = Get-ChildItem $here -Filter 'align-*.obj' | Sort-Object Name
    foreach ($o in $objs) {
        $n = $o.BaseName; $why = @()

        # what the object has: its code sections and its markers
        $obj = Read-Elf $o.FullName
        $code = @($obj.secs | Where-Object { ($_.flags -band 4) -and $_.size })          # SHF_EXECINSTR
        $marks = @(Get-Relocs $obj | Where-Object { $types -contains $_.type })
        foreach ($t in $types) {
            if (-not ($marks | Where-Object { $_.type -eq $t })) { $why += "the object has no $($markers[$t])" }
        }
        if (-not ($marks | Where-Object { $_.type -eq 253 -and $_.offset -eq $obj.secs[$_.secidx].size })) { $why += 'the object has no R_C6000_ALIGN at the end of its section' }
        if (@($code | Where-Object { $_.align -gt 32 }).Count -lt 2) { $why += 'the object has not two code sections aligned above 32' }

        $r = Invoke-Tool 'lnk6x' @('-mv6740', '--abi=eabi', '-i', $lib, 'ti-link.cmd', 'main.obj', $o.FullName, '-l', 'rts6x.lib', '--map_relocations', '-m', "$n.map", '-o', "$n.out")
        if ($r.code -ne 0) { $why += "lnk6x $($r.code): $($r.text)" }
        else {
            $run = Invoke-Tool 'sim6747' @('--run', "$n.out")
            if ($run.text -ne $expected) { $why += "the program printed '$($run.text)'" }

            # every code section: where the image has it (by a global name of the section), on its alignment, its bytes
            $image = Read-Elf (Join-Path $work "$n.out")
            foreach ($s in $code) {
                $name = $obj.syms | Where-Object { $_.shndx -eq $s.idx -and ($_.info -shr 4) -eq 1 } | Select-Object -First 1
                if (-not $name) { $why += "$($s.name) has no global name to find it by"; continue }
                $there = Get-SymAddr $image $name.name
                if (-not $there) { $why += "the image has no $($name.name)"; continue }
                $base = [uint32]($there.value - $name.value)
                if ($s.align -gt 1 -and $base % $s.align -ne 0) { $why += ('{0} at {1:x8} is not on its {2}-byte boundary' -f $s.name, $base, $s.align) }
                if (-not (Same-Bytes (Get-ImageBytes $image $base ([int]$s.size)) (Get-SecBytes $obj $s))) { $why += ('{0} at {1:x8} is not byte for byte the object''s' -f $s.name, $base) }
            }

            # the map: each marker counted as often as the object has it
            $map = Get-Content "$n.map"
            foreach ($t in $types) {
                $want = @($marks | Where-Object { $_.type -eq $t }).Count
                $line = $map | Where-Object { $_ -match ('^' + $markers[$t] + '\s+(\d+)\s') } | Select-Object -First 1
                $got = 0
                if ($line -and $line -match ('^' + $markers[$t] + '\s+(\d+)\s')) { $got = [int]$Matches[1] }
                if ($got -ne $want) { $why += "the map counts $got $($markers[$t]), the object has $want" }
            }
        }
        if ($why.Count -eq 0) { "{0,-22} as expected" -f $n; $pass++ }
        else { "{0,-22} FAILED: {1}" -f $n, ($why -join '; ') }
    }
    "$pass of $($objs.Count) as expected"
    if ($pass -ne $objs.Count -or $objs.Count -eq 0) { $failed = $true }
} finally { Pop-Location }
if ($failed) { "the work folder is kept: $work"; exit 1 }
Remove-Item $work -Recurse -Force
