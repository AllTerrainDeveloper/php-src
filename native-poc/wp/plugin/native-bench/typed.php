<?php
declare(native_execution=1);
// The same code with typed locals: what a plugin author would write for native mode.
function nb_mix(int $h, int $v): int {
    return (($h ^ $v) * 16777619) & 0x7FFFFFFF;
}
function nb_score(int $seed, int $n): int {
    int $acc = 0;
    for (int $i = 0; $i < $n; $i++) {
        $acc = ($acc + nb_mix($seed + $i, $i)) & 0x3FFFFFFF;
    }
    return $acc;
}
function nb_total(int $seeds, int $n): int {
    int $total = 0;
    for (int $s = 0; $s < $seeds; $s++) {
        $total = ($total + nb_score($s * 31, $n)) & 0x3FFFFFFF;
    }
    return $total;
}
