#!/bin/sh
# Reproduces the WordPress benchmark setup.
# Usage: setup.sh <work-dir> <wordpress-source-dir> <stock-php> <patched-php>
# Both PHP builds need mysqli/mysqlnd, ctype, filter, mbstring, session, tokenizer and opcache:
#   ./configure --disable-all --enable-cli --enable-opcache --enable-mysqlnd --with-mysqli \
#       --enable-ctype --enable-filter --enable-mbstring --disable-mbregex --enable-session --enable-tokenizer
set -e
WORK=$1; SRC=$2; STOCK=$3; PATCHED=$4
HERE=$(cd "$(dirname "$0")" && pwd)

# 1. WordPress core and one default theme, untouched
mkdir -p "$WORK/site/wp-content/themes" "$WORK/site/wp-content/mu-plugins"
rsync -a --exclude wp-config.php --exclude wp-content "$SRC/" "$WORK/site/"
rsync -a "$SRC/wp-content/themes/twentytwentyfive" "$WORK/site/wp-content/themes/"
cp "$HERE/wp-config.php" "$WORK/site/wp-config.php"
cp -R "$HERE/plugin/." "$WORK/site/wp-content/mu-plugins/"

# 2. a private MariaDB instance on port 33171
mkdir -p "$WORK/db"
[ -d "$WORK/db/data" ] || mariadb-install-db --no-defaults --datadir="$WORK/db/data" --auth-root-authentication-method=normal >/dev/null
mariadbd --no-defaults --datadir="$WORK/db/data" --socket="$WORK/db/mysql.sock" --pid-file="$WORK/db/mysql.pid" \
    --log-error="$WORK/db/mysql.err" --bind-address=127.0.0.1 --port=33171 >/dev/null 2>&1 &
while [ ! -S "$WORK/db/mysql.sock" ]; do sleep 1; done
mariadb --no-defaults --socket="$WORK/db/mysql.sock" -uroot -e "CREATE DATABASE IF NOT EXISTS wpbench;
    CREATE USER IF NOT EXISTS 'wpbench'@'127.0.0.1' IDENTIFIED BY 'wpbench-local';
    CREATE USER IF NOT EXISTS 'wpbench'@'localhost' IDENTIFIED BY 'wpbench-local';
    GRANT ALL ON wpbench.* TO 'wpbench'@'127.0.0.1'; GRANT ALL ON wpbench.* TO 'wpbench'@'localhost';"

# 3. install WordPress, 60 posts with comments, and the compute page; prints the ids
"$STOCK" -n -d memory_limit=512M -d date.timezone=UTC "$HERE/seed.php" "$WORK/site"

# 4. measure (post id and page id come from step 3):
echo "now run: $STOCK -n $HERE/bench.php $STOCK $PATCHED $WORK/site <post-id> <page-id> 200 3"
echo "stop the database with: kill \$(cat $WORK/db/mysql.pid)"
