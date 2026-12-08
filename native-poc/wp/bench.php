<?php
// WordPress benchmark: serves the same site with the stock and the patched PHP
// under several configurations and measures the time per request with ab.
// Usage: php bench.php <stock-php> <patched-php> <site-dir> <post-id> <page-id> [requests] [rounds]
[$self, $stock, $patched, $site, $postId, $pageId] = $argv;
$requests = (int) ($argv[6] ?? 300);
$rounds   = (int) ($argv[7] ?? 3);
$port = 8181;
$base = "http://127.0.0.1:$port";
$logDir = sys_get_temp_dir() . '/native-wp-bench-' . getmypid();
mkdir($logDir);

$common = [
    'memory_limit=256M', 'display_errors=0', 'log_errors=1', 'date.timezone=UTC',
    'opcache.memory_consumption=256', 'opcache.interned_strings_buffer=32',
    'opcache.max_accelerated_files=20000', 'opcache.validate_timestamps=0',
];
$off      = ['opcache.enable=0'];
$opcache  = ['opcache.enable=1', 'opcache.jit=disable'];
$tracing  = ['opcache.enable=1', 'opcache.jit_buffer_size=128M', 'opcache.jit=tracing'];
$function = ['opcache.enable=1', 'opcache.jit_buffer_size=128M', 'opcache.jit=function'];
$native   = ['zend.native_execution=1'];

// name => [binary, ini, plugin variant]
$configs = [
    'stock, no opcache'               => [$stock, $off, 'plain'],
    'stock, opcache'                  => [$stock, $opcache, 'plain'],
    'stock, opcache + tracing JIT'    => [$stock, $tracing, 'plain'],
    'stock, opcache + function JIT'   => [$stock, $function, 'plain'],
    'patched, opcache (switch off)'   => [$patched, $opcache, 'plain'],
    'patched, function JIT (switch off)' => [$patched, $function, 'plain'],
    'native, no opcache'              => [$patched, array_merge($off, $native), 'plain'],
    'native, opcache'                 => [$patched, array_merge($opcache, $native), 'plain'],
    'native, opcache + tracing JIT'   => [$patched, array_merge($tracing, $native), 'plain'],
    'native, opcache + function JIT'  => [$patched, array_merge($function, $native), 'plain'],
    'native, function JIT, typed plugin' => [$patched, array_merge($function, $native), 'typed'],
];
// BENCH_ONLY=<regex> restricts the run to the matching configurations
if (getenv('BENCH_ONLY')) {
    $configs = array_filter($configs, fn($name) => preg_match('/' . getenv('BENCH_ONLY') . '/', $name), ARRAY_FILTER_USE_KEY);
}
$pages = [
    'home'    => '/',
    'post'    => "/?p=$postId",
    'compute' => "/?page_id=$pageId",
];

function http_get(string $url): array {
    $ctx = stream_context_create(['http' => ['timeout' => 60, 'ignore_errors' => true]]);
    $body = @file_get_contents($url, false, $ctx);
    $headers = http_get_last_response_headers();
    $status = isset($headers[0]) ? (int) substr($headers[0], 9, 3) : 0;
    return [$status, $body === false ? '' : $body];
}
function median(array $a): float { sort($a); return $a[intdiv(count($a), 2)]; }
// what stays the same between two renderings of a page
function fingerprint(string $html): string {
    return md5(preg_replace('/\s+/', ' ', strip_tags($html)));
}

$results = [];
$reference = [];
foreach ($configs as $name => [$bin, $ini, $variant]) {
    $log = "$logDir/" . preg_replace('/[^a-z0-9]+/', '-', strtolower($name)) . '.log';
    $cmd = 'exec ' . escapeshellarg($bin) . ' -n';
    foreach (array_merge($common, $ini, ["error_log=$log"]) as $d) {
        $cmd .= ' -d ' . escapeshellarg($d);
    }
    $cmd .= " -S 127.0.0.1:$port -t " . escapeshellarg($site);
    $env = ['NATIVE_BENCH_VARIANT' => $variant, 'PATH' => getenv('PATH')];
    $proc = proc_open($cmd, [0 => ['file', '/dev/null', 'r'], 1 => ['file', "$log.out", 'w'], 2 => ['file', "$log.out", 'a']], $pipes, $site, $env);
    for ($i = 0; $i < 100; $i++) {
        usleep(100000);
        if (@fsockopen('127.0.0.1', $port, $e1, $e2, 0.2)) { break; }
    }
    [, $status] = http_get("$base/?native_bench_status=1");
    fprintf(STDERR, "%-38s %s\n", $name, $status);

    $row = ['status' => json_decode($status, true)];
    foreach ($pages as $page => $path) {
        // warm up: fills opcache, compiles hot code, primes WordPress caches
        for ($i = 0; $i < 30; $i++) { [$code, $body] = http_get($base . $path); }
        $fp = fingerprint($body);
        $reference[$page] ??= $fp;
        $row[$page] = ['ok' => $code === 200 && $fp === $reference[$page], 'bytes' => strlen($body)];
        $means = [];
        for ($r = 0; $r < $rounds; $r++) {
            $out = shell_exec("ab -q -n $requests -c 1 " . escapeshellarg($base . $path) . ' 2>&1');
            if (!preg_match('/Time per request:\s+([\d.]+) \[ms\] \(mean\)/', $out, $m)
             || preg_match('/Non-2xx responses:\s+(\d+)/', $out) || !preg_match('/Failed requests:\s+0\b/', $out)) {
                $row[$page]['ok'] = false;
                continue;
            }
            $means[] = (float) $m[1];
        }
        $row[$page]['ms'] = $means ? median($means) : NAN;
    }
    proc_terminate($proc);
    proc_close($proc);
    usleep(300000);
    $row['errors'] = is_file($log) ? count(file($log)) : 0;
    $results[$name] = $row;
}

printf("%-38s %10s %10s %10s  %s\n", 'configuration', 'home ms', 'post ms', 'compute ms', 'checks');
foreach ($results as $name => $row) {
    $ok = $row['home']['ok'] && $row['post']['ok'] && $row['compute']['ok'];
    printf("%-38s %10.2f %10.2f %10.2f  %s%s\n", $name, $row['home']['ms'], $row['post']['ms'], $row['compute']['ms'],
        $ok ? 'same output' : 'OUTPUT DIFFERS', $row['errors'] ? ", {$row['errors']} log lines" : ', no PHP errors');
}
echo "requests per measurement: $requests, rounds: $rounds (median of the means); logs: $logDir\n";
