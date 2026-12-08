<?php
declare(native_execution=1);
// Native-mode variant of mandel.php: same algorithm with typed locals.
function mandel(int $size, int $maxIter): int {
    int $inside = 0;
    for (int $y = 0; $y < $size; $y++) {
        float $ci = 2.0 * $y / $size - 1.0;
        for (int $x = 0; $x < $size; $x++) {
            float $cr = 2.0 * $x / $size - 1.5;
            float $zr = 0.0;
            float $zi = 0.0;
            int $i = 0;
            while ($i < $maxIter && $zr * $zr + $zi * $zi <= 4.0) {
                float $t = $zr * $zr - $zi * $zi + $cr;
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
