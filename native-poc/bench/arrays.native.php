<?php
declare(native_execution=1);
// Native-mode variant of arrays.php: same algorithm with typed locals and typed arrays.
function arrays(int $n): int {
    int $a[$n] = 0;
    float $f[$n] = 0.0;
    for (int $i = 0; $i < $n; $i++) {
        $a[$i] = ($i * 7) & 1023;
        $f[$i] = $i * 0.5;
    }
    float $d = 0.0;
    for (int $r = 0; $r < 10; $r++) {
        for (int $i = 1; $i < $n; $i++) {
            $a[$i] = ($a[$i] + $a[$i - 1]) & 0xFFFF;
            $d += $f[$i] * $a[$i];
        }
    }
    return $a[$n - 1] + (int)($d / 1e6);
}
$n = (int)($argv[1] ?? 5000000);
$t = hrtime(true);
$r = arrays($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
