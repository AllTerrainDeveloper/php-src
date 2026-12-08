<?php
declare(native_execution=1);
// Native-mode variant of fib.php: same algorithm with typed locals.
function fib(int $n): int {
    return $n < 2 ? $n : fib($n - 1) + fib($n - 2);
}
$n = (int)($argv[1] ?? 38);
$t = hrtime(true);
$r = fib($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
