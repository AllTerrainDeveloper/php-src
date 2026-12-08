<?php
declare(native_execution=1);
// Native-mode variant of calls.php: same algorithm with typed locals.
function step(int $x): int {
    return ($x * 3 + 1) & 0xFFFF;
}
function calls(int $n): int {
    int $s = 0;
    for (int $i = 0; $i < $n; $i++) {
        $s = ($s + step($i)) & 0x3FFFFFFF;
    }
    return $s;
}
$n = (int)($argv[1] ?? 100000000);
$t = hrtime(true);
$r = calls($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
