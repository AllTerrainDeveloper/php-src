<?php
declare(native_execution=1);
// Native-mode variant of sum.php: same algorithm with typed locals.
function calculate(int $n): int {
    int $result = 0;
    for (int $i = 0; $i < $n; $i++) {
        $result += $i;
    }
    return $result;
}
$n = (int)($argv[1] ?? 200000000);
$t = hrtime(true);
$r = calculate($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
