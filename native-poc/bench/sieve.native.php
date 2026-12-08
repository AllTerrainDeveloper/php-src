<?php
declare(native_execution=1);
// Native-mode variant of sieve.php: same algorithm with typed locals and a typed array.
function sieve(int $n): int {
    bool $flags[$n + 1] = true;
    int $count = 0;
    for (int $i = 2; $i <= $n; $i++) {
        if ($flags[$i]) {
            $count++;
            for (int $j = $i * $i; $j <= $n; $j += $i) {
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
