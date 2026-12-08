<?php
// Throwaway local benchmark site. Copied to <site>/wp-config.php by setup.sh.
define('DB_NAME', 'wpbench');
define('DB_USER', 'wpbench');
define('DB_PASSWORD', 'wpbench-local');
define('DB_HOST', '127.0.0.1:33171');
define('DB_CHARSET', 'utf8mb4');
define('DB_COLLATE', '');
foreach (['AUTH_KEY', 'SECURE_AUTH_KEY', 'LOGGED_IN_KEY', 'NONCE_KEY', 'AUTH_SALT', 'SECURE_AUTH_SALT', 'LOGGED_IN_SALT', 'NONCE_SALT'] as $k) {
    define($k, hash('sha256', 'native-poc-bench-' . $k));
}
$table_prefix = 'wp_';
define('WP_HOME', 'http://127.0.0.1:8181');
define('WP_SITEURL', 'http://127.0.0.1:8181');
define('WP_DEBUG', false);
// keep the measurement deterministic and offline
define('WP_HTTP_BLOCK_EXTERNAL', true);
define('DISABLE_WP_CRON', true);
define('AUTOMATIC_UPDATER_DISABLED', true);
define('WP_AUTO_UPDATE_CORE', false);
if (!defined('ABSPATH')) {
    define('ABSPATH', __DIR__ . '/');
}
require_once ABSPATH . 'wp-settings.php';
