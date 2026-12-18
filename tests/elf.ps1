<#
  elf.ps1 - a small reader of 32-bit little-endian ELF, for the tests of this folder (dot-source it).

    Read-Elf <file>             the file's bytes, its sections and its symbols
    Get-Relocs <elf>            every relocation: section, offset, type, symbol, addend
    Get-SymAddr <elf> <name>    the defined symbol of that name
    Get-ImageBytes <elf> <address> <length>     the bytes a linked image loads there
    Get-SecBytes <elf> <section>                a section's bytes
    Same-Bytes <a> <b>

  PowerShell's names are not case-sensitive: keep $elf and $Elf, $a and $A apart in a caller.
#>
function Read-ElfName([byte[]]$bytes, [int]$at) {
    $e = $at; while ($bytes[$e] -ne 0) { $e++ }
    [Text.Encoding]::ASCII.GetString($bytes, $at, $e - $at)
}
function Read-Elf([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    $shoff = [BitConverter]::ToUInt32($b, 0x20); $shes = [BitConverter]::ToUInt16($b, 0x2E)
    $shnum = [BitConverter]::ToUInt16($b, 0x30); $shstr = [BitConverter]::ToUInt16($b, 0x32)
    $secs = @()
    for ($i = 0; $i -lt $shnum; $i++) {
        $s = $shoff + $i * $shes
        $secs += [pscustomobject]@{ idx = $i; hdr = $s; nameoff = [BitConverter]::ToUInt32($b, $s); type = [BitConverter]::ToUInt32($b, $s + 4)
            flags = [BitConverter]::ToUInt32($b, $s + 8); addr = [BitConverter]::ToUInt32($b, $s + 12); off = [BitConverter]::ToUInt32($b, $s + 16)
            size = [BitConverter]::ToUInt32($b, $s + 20); link = [BitConverter]::ToUInt32($b, $s + 24); info = [BitConverter]::ToUInt32($b, $s + 28)
            align = [BitConverter]::ToUInt32($b, $s + 32); entsize = [BitConverter]::ToUInt32($b, $s + 36); name = '' }
    }
    foreach ($s in $secs) { $s.name = Read-ElfName $b ($secs[$shstr].off + $s.nameoff) }
    $syms = @()
    $st = $secs | Where-Object { $_.type -eq 2 } | Select-Object -First 1        # SHT_SYMTAB
    if ($st) {
        $str = $secs[$st.link]
        for ($k = 0; $k * 16 -lt $st.size; $k++) {
            $p = $st.off + $k * 16
            $syms += [pscustomobject]@{ idx = $k; name = (Read-ElfName $b ($str.off + [BitConverter]::ToUInt32($b, $p))); value = [BitConverter]::ToUInt32($b, $p + 4)
                size = [BitConverter]::ToUInt32($b, $p + 8); info = $b[$p + 12]; shndx = [BitConverter]::ToUInt16($b, $p + 14) }
        }
    }
    [pscustomobject]@{ path = $path; bytes = $b; secs = $secs; syms = $syms }
}
function Get-Relocs($elf) {
    $out = @()
    foreach ($s in $elf.secs | Where-Object { $_.type -eq 4 -or $_.type -eq 9 }) {   # SHT_RELA, SHT_REL
        $es = if ($s.entsize) { $s.entsize } elseif ($s.type -eq 4) { 12 } else { 8 }
        for ($k = 0; $k * $es -lt $s.size; $k++) {
            $p = $s.off + $k * $es; $ri = [BitConverter]::ToUInt32($elf.bytes, $p + 4)
            $out += [pscustomobject]@{ at = $p; sec = $elf.secs[$s.info].name; secidx = [int]$s.info; offset = [BitConverter]::ToUInt32($elf.bytes, $p)
                type = [int]($ri -band 0xFF); sym = [int]($ri -shr 8)
                addend = if ($s.type -eq 4) { [BitConverter]::ToInt32($elf.bytes, $p + 8) } else { 0 } }
        }
    }
    $out
}
function Get-SymAddr($elf, [string]$name) { $elf.syms | Where-Object { $_.name -eq $name -and $_.shndx -ne 0 } | Select-Object -First 1 }
function Get-ImageBytes($elf, [uint32]$addr, [int]$len) {
    $s = $elf.secs | Where-Object { ($_.flags -band 2) -and $_.type -ne 8 -and $addr -ge $_.addr -and $addr + $len -le $_.addr + $_.size } | Select-Object -First 1
    if (-not $s) { return $null }
    $r = New-Object byte[] $len; [Array]::Copy($elf.bytes, [int]($s.off + ($addr - $s.addr)), $r, 0, $len); , $r
}
function Get-SecBytes($elf, $sec) { $r = New-Object byte[] ([int]$sec.size); [Array]::Copy($elf.bytes, [int]$sec.off, $r, 0, [int]$sec.size); , $r }
function Same-Bytes($x, $y) {
    if ($null -eq $x -or $null -eq $y -or $x.Length -ne $y.Length) { return $false }
    for ($i = 0; $i -lt $x.Length; $i++) { if ($x[$i] -ne $y[$i]) { return $false } }
    $true
}
