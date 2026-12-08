<?php
declare(native_execution=1);
// Native-mode variant of mix.php: same algorithm with typed locals.
function mix(int $n): int {
    int $r = 1;
    for (int $i = 0; $i < $n; $i++) {
        $r = ($r + ($i ^ ($r >> 3))) & 0x3FFFFFFF;
    }
    return $r;
}
$n = (int)($argv[1] ?? 200000000);
$t = hrtime(true);
$r = mix($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
