<?php
/*
 * Plugin Name: Native bench
 * Description: A CPU-bound shortcode for the native execution benchmark, plus a status probe.
 */
// NATIVE_BENCH_VARIANT=typed loads the variant rewritten with typed locals (needs the patched PHP).
require __DIR__ . '/native-bench/' . (getenv('NATIVE_BENCH_VARIANT') === 'typed' ? 'typed.php' : 'plain.php');

add_shortcode('native_bench', function () {
    return '<p>score: ' . nb_total(1000, 2000) . '</p>';
});

// /?native_bench_status=1 reports what the server is actually running with
add_action('init', function () {
    if (isset($_GET['native_bench_status'])) {
        $s = function_exists('opcache_get_status') ? opcache_get_status(false) : false;
        header('Content-Type: application/json');
        echo json_encode([
            'php' => PHP_VERSION,
            'opcache' => $s ? $s['opcache_enabled'] : false,
            'jit' => $s && isset($s['jit']) ? ($s['jit']['on'] ? ini_get('opcache.jit') : 'off') : 'off',
            'native_execution' => ini_get('zend.native_execution'),
            'variant' => getenv('NATIVE_BENCH_VARIANT') ?: 'plain',
        ]);
        exit;
    }
});
