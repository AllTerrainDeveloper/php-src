<?php
// Sieve of Eratosthenes: array-heavy, expected to show the limit of the approach.
function sieve(int $n): int {
    $flags = array_fill(0, $n + 1, true);
    $count = 0;
    for ($i = 2; $i <= $n; $i++) {
        if ($flags[$i]) {
            $count++;
            for ($j = $i * $i; $j <= $n; $j += $i) {
                $flags[$j] = false;
            }
        }
    }
    return $count;
}
$n = (int)($argv[1] ?? 20000000);
$t = hrtime(true);
$r = sieve($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
