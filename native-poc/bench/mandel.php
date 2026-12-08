<?php
// Mandelbrot: float arithmetic in a nested loop.
function mandel(int $size, int $maxIter): int {
    $inside = 0;
    for ($y = 0; $y < $size; $y++) {
        $ci = 2.0 * $y / $size - 1.0;
        for ($x = 0; $x < $size; $x++) {
            $cr = 2.0 * $x / $size - 1.5;
            $zr = 0.0; $zi = 0.0;
            $i = 0;
            while ($i < $maxIter && $zr * $zr + $zi * $zi <= 4.0) {
                $t = $zr * $zr - $zi * $zi + $cr;
                $zi = 2.0 * $zr * $zi + $ci;
                $zr = $t;
                $i++;
            }
            if ($i === $maxIter) { $inside++; }
        }
    }
    return $inside;
}
$n = (int)($argv[1] ?? 1000);
$t = hrtime(true);
$r = mandel($n, 200);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
