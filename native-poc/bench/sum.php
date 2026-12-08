<?php
// Integer sum loop: the example from the proposal.
function calculate(int $n): int {
    $result = 0;
    for ($i = 0; $i < $n; $i++) {
        $result += $i;
    }
    return $result;
}
$n = (int)($argv[1] ?? 200000000);
$t = hrtime(true);
$r = calculate($n);
$t = hrtime(true) - $t;
echo "result=$r kernel_ms=", $t / 1e6, "\n";
