# Генератор картинок машины для экрана P1: src/ui/car_bitmaps.h
#
# Источник: чертёж «2008 Subaru Impreza Hatchback» с getoutlines.com,
#   https://getoutlines.com/blueprints/10415/2008-subaru-impreza-hatchback-blueprints
#   лицензия CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/), файл — source/subaru-impreza-5-door-2008.gif.
# Изменения: вырезаны виды, уменьшены со сглаживанием, цвета инвертированы, размечены двери.
#
# Что делает:
#   1. Вырезает виды спереди, сбоку (справа, нос вправо) и сзади.
#   2. Заливкой от точек-«затравок» находит области частей: 1 — передняя дверь, 2 — задняя дверь,
#      3 — пятая дверь, 4 — фонари. Линии чертежа — границы заливки; область больше kCap или
#      касающаяся края — отбрасывается (утекла в фон).
#   3. Уменьшает каждый вид до нужного размера (среднее по пикселям, линии усиливаются).
#   4. Пишет байт на пиксель: младшие 4 бита — яркость линии 0..15, биты 4..6 — номер части.
#
# Запуск (из корня проекта):  .\tools\car_bitmaps\gen_car_bitmaps.ps1
param(
    [string]$Source = (Join-Path $PSScriptRoot 'source\subaru-impreza-5-door-2008.gif'),
    [string]$Out = (Join-Path $PSScriptRoot '..\..\src\ui\car_bitmaps.h'),
    [string]$PreviewDir   # если задан — PNG-превью каждого вида (части цветом)
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Text;

public static class CarGen {
    const int kWhite = 200;   // светлее — «пусто», темнее — линия (граница заливки)
    const int kCap = 60000;   // больше пикселей — заливка утекла в фон

    public static byte[] Gray(Bitmap src, out int w, out int h) {
        w = src.Width; h = src.Height;
        Bitmap b = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (Graphics g = Graphics.FromImage(b)) { g.Clear(Color.White); g.DrawImage(src, 0, 0, w, h); }
        byte[] gray = new byte[w * h];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                Color c = b.GetPixel(x, y);
                gray[y * w + x] = (byte)((c.R * 30 + c.G * 59 + c.B * 11) / 100);
            }
        b.Dispose();
        return gray;
    }

    // Заливка от (sx, sy) по «пустым» пикселям внутри прямоугольника вида.
    static void Fill(byte[] g, int w, int x0, int y0, int x1, int y1, int sx, int sy, byte[] label, byte id) {
        int idx = sy * w + sx;
        if (sx < x0 || sx > x1 || sy < y0 || sy > y1) return;
        if (g[idx] < kWhite || label[idx] != 0) return;
        List<int> region = new List<int>();
        Queue<int> q = new Queue<int>();
        bool[] seen = new bool[g.Length];
        q.Enqueue(idx); seen[idx] = true;
        bool leaked = false;
        while (q.Count > 0) {
            int p = q.Dequeue();
            region.Add(p);
            if (region.Count > kCap) { leaked = true; break; }
            int px = p % w, py = p / w;
            if (px <= x0 || px >= x1 || py <= y0 || py >= y1) { leaked = true; break; }
            int[] nb = { p - 1, p + 1, p - w, p + w };
            foreach (int n in nb) {
                if (seen[n]) continue;
                seen[n] = true;
                if (g[n] >= kWhite && label[n] == 0) q.Enqueue(n);
            }
        }
        if (leaked) return;
        foreach (int p in region) label[p] = id;
    }

    // seeds: "id:x,y;id:x,y0-y1;..." — точка или вертикальный столбец затравок с шагом 3.
    public static void Seeds(byte[] g, int w, int x0, int y0, int x1, int y1, string seeds, byte[] label) {
        foreach (string s in seeds.Split(new char[] { ';' }, StringSplitOptions.RemoveEmptyEntries)) {
            string[] a = s.Split(':');
            byte id = byte.Parse(a[0]);
            string[] xy = a[1].Split(',');
            int x = int.Parse(xy[0]);
            if (xy[1].Contains("-")) {
                string[] r = xy[1].Split('-');
                for (int y = int.Parse(r[0]); y <= int.Parse(r[1]); y += 3) Fill(g, w, x0, y0, x1, y1, x, y, label, id);
            } else {
                Fill(g, w, x0, y0, x1, y1, x, int.Parse(xy[1]), label, id);
            }
        }
    }

    // Уменьшение вида в рамку maxW × maxH с сохранением пропорций; C++-массив.
    public static string Emit(byte[] g, byte[] label, int w, int x0, int y0, int x1, int y1,
                              int maxW, int maxH, string name, int[] partStats, string preview) {
        int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
        double k = Math.Min((double)maxW / cw, (double)maxH / ch);
        int ow = (int)Math.Round(cw * k), oh = (int)Math.Round(ch * k);
        Bitmap pv = preview != null ? new Bitmap(ow, oh) : null;
        Color[] pc = { Color.White, Color.Red, Color.Orange, Color.DeepSkyBlue, Color.Magenta, Color.White, Color.White, Color.White };
        StringBuilder sb = new StringBuilder();
        sb.AppendFormat("static const uint8_t k{0}Px[{1} * {2}] = {{\n", name, ow, oh);
        int col = 0;
        for (int oy = 0; oy < oh; oy++) {
            for (int ox = 0; ox < ow; ox++) {
                int sx0 = x0 + (int)(ox / k), sx1 = Math.Max(sx0 + 1, x0 + (int)((ox + 1) / k));
                int sy0 = y0 + (int)(oy / k), sy1 = Math.Max(sy0 + 1, y0 + (int)((oy + 1) / k));
                double dark = 0; int n = 0;
                int[] cnt = new int[8];
                for (int sy = sy0; sy < sy1 && sy <= y1; sy++)
                    for (int sx = sx0; sx < sx1 && sx <= x1; sx++) {
                        int p = sy * w + sx;
                        dark += (255 - g[p]) / 255.0; n++;
                        cnt[label[p]]++;
                    }
                double v = n > 0 ? dark / n : 0;
                // Тонкие линии при уменьшении бледнеют — усиливаем
                v = Math.Sqrt(Math.Min(1.0, v * 2.2));
                int lv = (int)Math.Round(v * 15);
                int part = 0, best = 0;
                for (int i = 1; i < 8; i++) if (cnt[i] > best) { best = cnt[i]; part = i; }
                if (best * 3 < n) part = 0;  // часть занимает меньше трети — не отмечаем
                partStats[part]++;
                if (pv != null) {
                    Color c = pc[part];
                    int bg = part != 0 ? 60 : 0;
                    pv.SetPixel(ox, oy, Color.FromArgb(Math.Min(255, bg + c.R * lv / 15), c.G * lv / 15, Math.Min(255, c.B * lv / 15)));
                }
                sb.Append((part << 4) | lv);
                sb.Append(',');
                if (++col == 32) { sb.Append('\n'); col = 0; } else sb.Append(' ');
            }
        }
        if (pv != null) { pv.Save(preview, ImageFormat.Png); pv.Dispose(); }
        sb.Append("\n};\n");
        sb.AppendFormat("constexpr CarBitmap k{0}{{{1}, {2}, k{0}Px}};\n\n", name, ow, oh);
        return sb.ToString();
    }
}
'@

$src = [System.Drawing.Bitmap]::FromFile((Resolve-Path $Source))
$w = 0; $h = 0
$gray = [CarGen]::Gray($src, [ref]$w, [ref]$h)
$src.Dispose()
$label = New-Object byte[] ($w * $h)

# Виды на чертеже 1251×934: прямоугольник (x0, y0, x1, y1) без антенн, затравки частей
$views = @(
    @{ Name = 'Side';  Rect = @(15, 38, 1226, 445)
       Seeds = '1:600,85-355;1:760,130-355;1:680,90-355;2:380,100-355;2:470,85-355;2:430,90-355;4:95,195;4:120,200;4:80,205;4:110,190'
       Sizes = @(@('SideBig', 480, 165), @('SideMid', 440, 150), @('SideSmall', 320, 104)) },
    @{ Name = 'Front'; Rect = @(687, 515, 1233, 925); Seeds = ''
       Sizes = @(@('FrontBig', 300, 190), @('FrontSmall', 124, 100)) },
    @{ Name = 'Rear';  Rect = @(13, 515, 557, 925)
       Seeds = '3:285,552-735;3:200,570-735;3:370,570-735;4:105,680;4:140,680;4:120,672;4:440,680;4:465,680;4:450,672'
       Sizes = @(@('RearBig', 300, 190), @('RearMid', 200, 150), @('RearSmall', 124, 100)) }
)

$sb = New-Object System.Text.StringBuilder
[void]$sb.Append(@"
// СГЕНЕРИРОВАНО tools/car_bitmaps/gen_car_bitmaps.ps1 — не править руками.
//
// Картинки машины: «2008 Subaru Impreza Hatchback», getoutlines.com,
// https://getoutlines.com/blueprints/10415/2008-subaru-impreza-hatchback-blueprints
// Лицензия CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/).
// Изменено: вырезаны виды, уменьшены, инвертированы, размечены двери.
//
// Пиксель — байт: биты 0..3 — яркость линии (0 — фон, 15 — линия), биты 4..6 — часть:
// 0 — кузов, 1 — передняя дверь, 2 — задняя дверь, 3 — пятая дверь, 4 — фонари.
// Вид сбоку — правый борт (нос вправо); левый борт рисуется зеркально.
#pragma once
#include <stdint.h>

namespace carbmp {

struct CarBitmap {
  uint16_t w, h;
  const uint8_t* px;
};

enum PartId : uint8_t { kBody = 0, kFrontDoor = 1, kRearDoor = 2, kHatch = 3, kTail = 4 };


"@)
foreach ($v in $views) {
    $r = $v.Rect
    if ($v.Seeds) { [CarGen]::Seeds($gray, $w, $r[0], $r[1], $r[2], $r[3], $v.Seeds, $label) }
    foreach ($s in $v.Sizes) {
        $stats = New-Object int[] 8
        $pv = $null
        if ($PreviewDir) { $pv = Join-Path (Resolve-Path $PreviewDir) ($s[0] + ".png") }
        [void]$sb.Append([CarGen]::Emit($gray, $label, $w, $r[0], $r[1], $r[2], $r[3], $s[1], $s[2], $s[0], $stats, $pv))
        Write-Host ("{0}: части 1..4 = {1} {2} {3} {4} пикс." -f $s[0], $stats[1], $stats[2], $stats[3], $stats[4])
    }
}
[void]$sb.Append("}  // namespace carbmp`n")
[System.IO.File]::WriteAllText((Join-Path (Resolve-Path (Split-Path $Out)) (Split-Path $Out -Leaf)), $sb.ToString(), (New-Object System.Text.UTF8Encoding $false))
Write-Host "Записано: $Out"
