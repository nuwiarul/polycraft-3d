param(
    [string]$SourceImage = "",
    [string]$OutDir = "",
    [string]$HeaderOut = "",
    [string]$EmbedIntoExe = ""
)

$ErrorActionPreference = "Stop"
if (-not $OutDir) { $OutDir = Join-Path $PSScriptRoot "assets" }
if (-not $HeaderOut) { $HeaderOut = Join-Path $PSScriptRoot "app_icon_data.h" }
Add-Type -AssemblyName System.Drawing

function New-RoundedRectPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2.0
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}

function Resize-WithMask([System.Drawing.Bitmap]$src, [int]$size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $pad = if ($size -ge 64) { [math]::Round($size * 0.03) } else { 0 }
    $dw = $size - $pad * 2
    $rad = [float]($dw * 0.215)
    $clip = New-RoundedRectPath $pad $pad $dw $dw $rad
    $g.SetClip($clip)
    $g.DrawImage($src, (New-Object System.Drawing.Rectangle($pad, $pad, $dw, $dw)))
    $g.ResetClip()
    $clip.Dispose()
    $g.Dispose()
    return $bmp
}

function Bitmap-ToPngBytes([System.Drawing.Bitmap]$bmp) {
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    [byte[]]$bytes = $ms.ToArray()
    $ms.Dispose()
    return ,$bytes
}

function Build-IcoFromSource([string]$srcPath, [string]$outDir, [string]$headerPath) {
    if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }

    $raw = [System.Drawing.Bitmap]::new($srcPath)
    # Detect bright border of the rounded-square tile automatically so outer margin is cleanly cropped
    $w = $raw.Width; $h = $raw.Height
    $midY = [int]($h / 2)
    $midX = [int]($w / 2)
    $bg = $raw.GetPixel(4, 4)
    $left = 0
    for ($x = 0; $x -lt $midX; $x++) {
        $p = $raw.GetPixel($x, $midY)
        $diff = [math]::Abs($p.R - $bg.R) + [math]::Abs($p.G - $bg.G) + [math]::Abs($p.B - $bg.B)
        if ($diff -gt 24) { $left = $x; break }
    }
    $right = $w - 1
    for ($x = $w - 1; $x -gt $midX; $x--) {
        $p = $raw.GetPixel($x, $midY)
        $diff = [math]::Abs($p.R - $bg.R) + [math]::Abs($p.G - $bg.G) + [math]::Abs($p.B - $bg.B)
        if ($diff -gt 24) { $right = $x; break }
    }
    $top = 0
    for ($y = 0; $y -lt $midY; $y++) {
        $p = $raw.GetPixel($midX, $y)
        $diff = [math]::Abs($p.R - $bg.R) + [math]::Abs($p.G - $bg.G) + [math]::Abs($p.B - $bg.B)
        if ($diff -gt 24) { $top = $y; break }
    }
    $bottom = $h - 1
    for ($y = $h - 1; $y -gt $midY; $y--) {
        $p = $raw.GetPixel($midX, $y)
        $diff = [math]::Abs($p.R - $bg.R) + [math]::Abs($p.G - $bg.G) + [math]::Abs($p.B - $bg.B)
        if ($diff -gt 24) { $bottom = $y; break }
    }

    $cw = $right - $left + 1
    $ch = $bottom - $top + 1
    $side = [math]::Min($cw, $ch)
    $cx = $left + [int](($cw - $side) / 2)
    $cy = $top + [int](($ch - $side) / 2)
    Write-Host "Detected tile crop: x=$cx y=$cy side=$side (from ${w}x${h})"

    $cropped = New-Object System.Drawing.Bitmap($side, $side, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $gc = [System.Drawing.Graphics]::FromImage($cropped)
    $gc.DrawImage($raw, (New-Object System.Drawing.Rectangle(0, 0, $side, $side)), (New-Object System.Drawing.Rectangle($cx, $cy, $side, $side)), [System.Drawing.GraphicsUnit]::Pixel)
    $gc.Dispose()
    $raw.Dispose()

    # Save 512x512 transparent PNG preview
    $png512Bmp = Resize-WithMask $cropped 512
    $png512Path = Join-Path $outDir "app_icon.png"
    $png512Bmp.Save($png512Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $png512Bmp.Dispose()

    # Build multi-size PNG-compressed ICO (16, 24, 32, 48, 64, 128, 256)
    $sizes = @(16, 24, 32, 48, 64, 128, 256)
    $entries = @()
    foreach ($sz in $sizes) {
        $b = Resize-WithMask $cropped $sz
        $bytes = Bitmap-ToPngBytes $b
        $b.Dispose()
        $entries += @{ Size = $sz; Bytes = $bytes }
    }
    $cropped.Dispose()

    $icoPath = Join-Path $outDir "app_icon.ico"
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    # ICONDIR header
    $bw.Write([uint16]0)
    $bw.Write([uint16]1) # 1 = ICO
    $bw.Write([uint16]$entries.Count)
    $offset = 6 + 16 * $entries.Count
    foreach ($e in $entries) {
        $dim = if ($e.Size -ge 256) { [byte]0 } else { [byte]$e.Size }
        $bw.Write($dim)
        $bw.Write($dim)
        $bw.Write([byte]0)
        $bw.Write([byte]0)
        $bw.Write([uint16]1)
        $bw.Write([uint16]32)
        $bw.Write([uint32]$e.Bytes.Length)
        $bw.Write([uint32]$offset)
        $offset += $e.Bytes.Length
    }
    foreach ($e in $entries) {
        [byte[]]$png = $e.Bytes
        $bw.Write($png, 0, $png.Length)
    }
    $bw.Flush()
    [System.IO.File]::WriteAllBytes($icoPath, $ms.ToArray())
    $bw.Dispose()
    $ms.Dispose()
    Write-Host "Wrote $icoPath ($( (Get-Item $icoPath).Length ) bytes) and $png512Path"

    # Generate compact C header with 16x16 and 48x48 PNG bytes for runtime WM_SETICON
    if ($headerPath) {
        $e16 = ($entries | Where-Object { $_.Size -eq 16 }).Bytes
        $e48 = ($entries | Where-Object { $_.Size -eq 48 }).Bytes
        $sb = New-Object System.Text.StringBuilder
        [void]$sb.AppendLine("// Auto-generated Windows application icon PNG payloads (16x16 & 48x48)")
        [void]$sb.AppendLine("#pragma once")
        [void]$sb.AppendLine("#include <stdint.h>")
        [void]$sb.AppendLine("#include <stddef.h>")
        foreach ($pair in @(@("GV_ICON_16_PNG", $e16), @("GV_ICON_48_PNG", $e48))) {
            $name = $pair[0]; $arr = $pair[1]
            [void]$sb.AppendLine("static const uint8_t ${name}[] = {")
            for ($i = 0; $i -lt $arr.Length; $i += 16) {
                $end = [math]::Min($i + 15, $arr.Length - 1)
                $line = ($arr[$i..$end] | ForEach-Object { "0x{0:X2}" -f $_ }) -join ","
                [void]$sb.AppendLine("    $line,")
            }
            [void]$sb.AppendLine("};")
        }
        [System.IO.File]::WriteAllText($headerPath, $sb.ToString(), [System.Text.Encoding]::ASCII)
        Write-Host "Wrote $headerPath (16px=$($e16.Length)B, 48px=$($e48.Length)B)"
    }
}

$win32Code = @"
using System;
using System.IO;
using System.Runtime.InteropServices;

public static class PeIconStamper {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr BeginUpdateResourceW(string pFileName, bool bDeleteExistingResources);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool EndUpdateResourceW(IntPtr hUpdate, bool fDiscard);

    public static void EmbedIco(string exePath, string icoPath) {
        byte[] ico = File.ReadAllBytes(icoPath);
        if (ico.Length < 6) throw new Exception("Invalid ICO file");
        ushort count = BitConverter.ToUInt16(ico, 4);
        if (count == 0) throw new Exception("ICO has 0 images");

        IntPtr hUpdate = BeginUpdateResourceW(exePath, false);
        if (hUpdate == IntPtr.Zero) throw new Exception("BeginUpdateResourceW failed: " + Marshal.GetLastWin32Error());

        try {
            // Build GRPICONDIR (6 + 14 * count bytes)
            byte[] grp = new byte[6 + 14 * count];
            Buffer.BlockCopy(ico, 0, grp, 0, 6);
            IntPtr RT_ICON = (IntPtr)3;
            IntPtr RT_GROUP_ICON = (IntPtr)14;
            ushort lang = 0x0409; // en-US

            for (int i = 0; i < count; i++) {
                int srcOff = 6 + i * 16;
                int dstOff = 6 + i * 14;
                // Copy first 12 bytes (width, height, colorCount, reserved, planes, bitCount, bytesInRes)
                Buffer.BlockCopy(ico, srcOff, grp, dstOff, 12);
                ushort iconId = (ushort)(i + 1);
                grp[dstOff + 12] = (byte)(iconId & 0xFF);
                grp[dstOff + 13] = (byte)((iconId >> 8) & 0xFF);

                uint imgBytes = BitConverter.ToUInt32(ico, srcOff + 8);
                uint imgOff = BitConverter.ToUInt32(ico, srcOff + 12);
                byte[] imgData = new byte[imgBytes];
                Buffer.BlockCopy(ico, (int)imgOff, imgData, 0, (int)imgBytes);

                if (!UpdateResourceW(hUpdate, RT_ICON, (IntPtr)iconId, lang, imgData, imgBytes)) {
                    throw new Exception("UpdateResourceW(RT_ICON) failed: " + Marshal.GetLastWin32Error());
                }
            }

            if (!UpdateResourceW(hUpdate, RT_GROUP_ICON, (IntPtr)1, lang, grp, (uint)grp.Length)) {
                throw new Exception("UpdateResourceW(RT_GROUP_ICON) failed: " + Marshal.GetLastWin32Error());
            }

            if (!EndUpdateResourceW(hUpdate, false)) {
                throw new Exception("EndUpdateResourceW failed: " + Marshal.GetLastWin32Error());
            }
        } catch {
            EndUpdateResourceW(hUpdate, true);
            throw;
        }
    }
}
"@

if ($SourceImage) {
    Build-IcoFromSource $SourceImage $OutDir $HeaderOut
}

if ($EmbedIntoExe) {
    $icoPath = Join-Path $OutDir "app_icon.ico"
    if (-not (Test-Path $icoPath)) { throw "ICO not found at $icoPath" }
    Add-Type -TypeDefinition $win32Code -Language CSharp
    [PeIconStamper]::EmbedIco($EmbedIntoExe, $icoPath)
    Write-Host "Embedded $icoPath into $EmbedIntoExe successfully!"
}
