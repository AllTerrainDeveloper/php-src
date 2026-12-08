<?php
// Benchmark runner. Usage: php run.php <stock-php> [runs] [patched-php]
// Runs every workload under every configuration, reports the median of each metric.
$php  = $argv[1] ?? PHP_BINARY;
$runs = (int)($argv[2] ?? 5);
$dir  = __DIR__;

$workloads = ['sum' => 200000000, 'mix' => 200000000, 'mandel' => 1000, 'fib' => 38, 'calls' => 100000000, 'sieve' => 20000000, 'arrays' => 5000000];
$jit = '-d opcache.enable_cli=1 -d opcache.jit_buffer_size=64M';
$configs = [
    'php-interp'   => fn($w, $n) => "$php -n -d memory_limit=-1 $dir/$w.php $n",
    'php-opcache'  => fn($w, $n) => "$php -n -d memory_limit=-1 -d opcache.enable_cli=1 -d opcache.jit=disable $dir/$w.php $n",
    'php-tracing'  => fn($w, $n) => "$php -n -d memory_limit=-1 $jit -d opcache.jit=tracing $dir/$w.php $n",
    'php-function' => fn($w, $n) => "$php -n -d memory_limit=-1 $jit -d opcache.jit=function $dir/$w.php $n",
    'c-O2'         => fn($w, $n) => "$dir/bench_c $w $n",
];
// Patched binary (second argument): typed-local variants under the function JIT,
// plus the untyped source on the same binary to show the change costs nothing there.
$patched = $argv[3] ?? null;
if ($patched) {
    $configs = [
        'php-interp'    => $configs['php-interp'],
        'php-opcache'   => $configs['php-opcache'],
        'php-tracing'   => $configs['php-tracing'],
        'php-function'  => $configs['php-function'],
        'patched-plain' => fn($w, $n) => "$patched -n -d memory_limit=-1 $jit -d opcache.jit=function $dir/$w.php $n",
        'native-func'   => fn($w, $n) => "$patched -n -d memory_limit=-1 $jit -d opcache.jit=function $dir/$w.native.php $n",
        'native-trace'  => fn($w, $n) => "$patched -n -d memory_limit=-1 $jit -d opcache.jit=tracing $dir/$w.native.php $n",
        'native-opcache'=> fn($w, $n) => "$patched -n -d memory_limit=-1 -d opcache.enable_cli=1 -d opcache.jit=disable $dir/$w.native.php $n",
        'native-interp' => fn($w, $n) => "$patched -n -d memory_limit=-1 $dir/$w.native.php $n",
        'c-O2'          => $configs['c-O2'],
    ];
}

function median(array $a): float { sort($a); return $a[intdiv(count($a), 2)]; }

$rows = [];
foreach ($workloads as $w => $n) {
    $expected = null;
    foreach ($configs as $c => $cmd) {
        $kernel = $wall = $rss = [];
        for ($i = 0; $i < $runs; $i++) {
            $out = shell_exec('/usr/bin/time -l ' . $cmd($w, $n) . ' 2>&1');
            if (!preg_match('/result=(-?\d+) kernel_ms=([\d.]+)/', $out, $m)) { fwrite(STDERR, "FAILED $w $c:\n$out\n"); continue 2; }
            $expected ??= $m[1];
            if ($m[1] !== $expected) { fwrite(STDERR, "MISMATCH $w $c: {$m[1]} vs $expected\n"); }
            $kernel[] = (float)$m[2];
            preg_match('/([\d.]+) real/', $out, $r);                        $wall[] = (float)$r[1] * 1000;
            preg_match('/(\d+)\s+maximum resident set size/', $out, $r);     $rss[]  = (int)$r[1] / 1048576;
        }
        $rows[] = [$w, $c, median($kernel), median($wall), median($rss)];
        fwrite(STDERR, '.');
    }
}
fwrite(STDERR, "\n");
printf("%-8s %-13s %12s %10s %10s\n", 'workload', 'config', 'kernel_ms', 'wall_ms', 'rss_mb');
foreach ($rows as [$w, $c, $k, $wl, $r]) printf("%-8s %-13s %12.1f %10.0f %10.1f\n", $w, $c, $k, $wl, $r);
