<?php
// Installs WordPress into the benchmark database and fills it with content.
// Usage: php seed.php <site-dir>
$site = rtrim($argv[1], '/');
define('WP_INSTALLING', true);
$_SERVER['HTTP_HOST'] = '127.0.0.1:8181';
$_SERVER['REQUEST_URI'] = '/';
$_SERVER['SERVER_PROTOCOL'] = 'HTTP/1.1';
require $site . '/wp-load.php';
require ABSPATH . 'wp-admin/includes/upgrade.php';
if (!is_blog_installed()) {
    wp_install('Native PHP bench', 'bench_admin', 'bench@example.test', false, '', bin2hex(random_bytes(16)));
}
switch_theme('twentytwentyfive');
update_option('permalink_structure', '');
update_option('posts_per_page', 10);
update_option('blogdescription', 'Local benchmark site');
mt_srand(42);
$words = explode(' ', 'lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et dolore magna aliqua enim ad minim veniam quis nostrud exercitation ullamco laboris nisi aliquip ex ea commodo consequat duis aute irure in reprehenderit voluptate velit esse cillum fugiat nulla pariatur');
$sentence = function () use ($words) {
    $n = mt_rand(8, 18); $s = [];
    for ($i = 0; $i < $n; $i++) { $s[] = $words[mt_rand(0, count($words) - 1)]; }
    return ucfirst(implode(' ', $s)) . '.';
};
$cats = [];
foreach (['News', 'Guides', 'Reviews', 'Notes'] as $c) {
    $t = wp_insert_term($c, 'category');
    $cats[] = is_wp_error($t) ? (int) $t->get_error_data() : (int) $t['term_id'];
}
$existing = wp_count_posts('post')->publish;
for ($p = $existing; $p < 60; $p++) {
    $body = '';
    for ($k = 0; $k < 6; $k++) {
        $para = [];
        for ($j = 0; $j < 5; $j++) { $para[] = $sentence(); }
        $body .= "<!-- wp:paragraph -->\n<p>" . implode(' ', $para) . "</p>\n<!-- /wp:paragraph -->\n\n";
    }
    $id = wp_insert_post([
        'post_title' => rtrim($sentence(), '.'), 'post_content' => $body, 'post_status' => 'publish',
        'post_author' => 1, 'post_category' => [$cats[$p % count($cats)]],
        'tags_input' => [$words[$p % 20], $words[($p * 7) % 20], $words[($p * 3) % 20]],
        'post_date' => gmdate('Y-m-d H:i:s', 1750000000 + $p * 3600),
    ]);
    for ($c = 0; $c < 4; $c++) {
        wp_insert_comment(['comment_post_ID' => $id, 'comment_author' => 'Reader ' . $c, 'comment_author_email' => "reader$c@example.test",
            'comment_content' => $sentence() . ' ' . $sentence(), 'comment_approved' => 1]);
    }
}
if (!get_page_by_path('compute')) {
    wp_insert_post(['post_title' => 'Compute', 'post_name' => 'compute', 'post_type' => 'page', 'post_status' => 'publish',
        'post_content' => "<!-- wp:shortcode -->\n[native_bench]\n<!-- /wp:shortcode -->"]);
}
$post = get_posts(['numberposts' => 1, 'orderby' => 'ID', 'order' => 'ASC'])[0];
$page = get_page_by_path('compute');
echo json_encode(['post' => $post->ID, 'page' => $page->ID, 'posts' => (int) wp_count_posts('post')->publish]), "\n";
