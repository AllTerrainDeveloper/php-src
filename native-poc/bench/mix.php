<?php
// Integer loop a C compiler cannot reduce to a closed formula.
function mix(int $n): int {
    $r = 1;
    for ($i = 0; $i < $n; $i++) {
        $r = ($r + ($i ^ ($r >> 3))) & 0x3FFFFFFF;
    }
    return $r;
}
$n = (int)($argv[1] ?? 200000000);
$t = hrtime(true);
$r = mix($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
