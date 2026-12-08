<?php
// Int and float arrays: fill, then repeated prefix sums and a dot product.
function arrays($n) {
    $a = array_fill(0, $n, 0);
    $f = array_fill(0, $n, 0.0);
    for ($i = 0; $i < $n; $i++) {
        $a[$i] = ($i * 7) & 1023;
        $f[$i] = $i * 0.5;
    }
    $d = 0.0;
    for ($r = 0; $r < 10; $r++) {
        for ($i = 1; $i < $n; $i++) {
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
