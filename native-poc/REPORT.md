# Native execution mode for PHP — final report

Proof of concept on php-src master (8.7.0-dev), macOS arm64, NTS release builds.
All changes are uncommitted on branch `native-execution-poc`.

## Summary

- Typed code under the function JIT runs **1.2x to 6.4x faster** than the same algorithm on stock PHP with the function JIT. The biggest gains are in call-heavy code (fib 4.0x, calls 4.4x) and typed arrays (sieve 6.4x, arrays 3.0x). Float loops (mandel) were already near C and do not change.
- Typed arrays cut memory sharply: the sieve drops from 315 MB to 29 MB.
- **WordPress runs unmodified** with the mode switched on globally by one INI setting. Core pages are neither faster nor slower (within ±3 ms noise). A compute-heavy plugin page drops from 46.6 ms to 30.7 ms with the switch alone, no source changes.
- WordPress core gains nothing because none of its functions qualify for the fast path: of 7,081 functions the JIT compiled on a front-page request, only the 3 benchmark-plugin functions got native versions.
- Two regressions remain, both for typed code under the tracing JIT: `sum` (96 → 295 ms) and `arrays` (261 → 634 ms). The function JIT is the mode this work targets.

## What was built

| Phase | Feature | Effect |
|---|---|---|
| 1 | `declare(native_execution=1);` | Per-file opt-in |
| 2 | Typed locals: `int $i = 0;`, `float $x = 0.0;`, `bool $b = true;` | The type is enforced on every write; int overflow throws `TypeError` instead of silently becoming float, so the JIT keeps the value in a machine register |
| 3 | Direct native calls: functions with int/float parameters and return and scalar-only bodies get a second compiled version using the C calling convention | Calls between such functions skip PHP call frames, argument boxing and return checks |
| 4 | Typed arrays: `int $a[$n] = 0;` (also `float`, `bool`) | Fixed length, bounds-checked, raw storage: 8 bytes per int/float, 1 byte per bool |
| 5a | Type checks removed at compile time when provable (`$zr = $t` with both declared `float`) | Fewer instructions before opcache is involved |
| 5b | The remaining check is folded into the assignment/increment instruction | The interpreter runs one instruction instead of two |
| Switch | INI setting `zend.native_execution=1` | Turns the mode on for every file; `declare(native_execution=0);` opts a file out |

The switch is what lets WordPress run without patches: untyped code keeps standard PHP behaviour, and the engine applies direct native calls wherever a function's signature already qualifies.

## Synthetic benchmarks

Time in ms, median of 5 runs, lower is better. "Stock" is unpatched PHP running the plain script; "native" is the patched PHP running the typed script. C is built with `-O2`. Raw data: [bench/results-final.txt](bench/results-final.txt).

| Benchmark | Stock, function JIT | Native, function JIT | Speedup | Stock, tracing JIT | C |
|---|---:|---:|---:|---:|---:|
| sum | 160.3 | 129.2 | 1.24x | 96.3 | folded away |
| mix | 299.3 | 254.1 | 1.18x | 252.9 | 250.7 |
| mandel | 297.4 | 291.0 | 1.02x | 298.1 | 311.7 |
| fib | 847.5 | 209.8 | 4.04x | 688.6 | 119.8 |
| calls | 851.4 | 193.5 | 4.40x | 487.9 | 95.9 |
| sieve | 685.5 | 107.4 | 6.38x | 450.3 | 96.6 |
| arrays | 585.6 | 196.0 | 2.99x | 261.4 | 65.6 |

Native mode under the function JIT beats stock PHP's fastest mode (tracing JIT) on fib, calls, sieve and arrays, ties it on mix and mandel, and loses on sum.

Peak memory:

| Benchmark | Stock | Native | C |
|---|---:|---:|---:|
| sieve | 314.8 MB | 28.8 MB | 20.1 MB |
| arrays | 162.4 MB | 86.0 MB | 77.4 MB |

Untyped scripts on the patched binary run at stock speed (for example fib 846.8 vs 847.5, mix 300.8 vs 299.3).

### Other execution modes

Stock plain script → patched typed script, in ms.

| Benchmark | Interpreter | Opcache, no JIT | Tracing JIT |
|---|---|---|---|
| sum | 1535 → 1479 | 1341 → 1407 | 96 → 295 |
| mix | 3069 → 3134 | 2626 → 2637 | 253 → 256 |
| mandel | 3810 → 3864 | 2573 → 2569 | 298 → 302 |
| fib | 3674 → 3658 | 3931 → 3891 | 689 → 685 |
| calls | 3729 → 3708 | 3187 → 3181 | 488 → 385 |
| sieve | 1553 → 791 | 1184 → 754 | 450 → 332 |
| arrays | 1754 → 1652 | 1628 → 1511 | 261 → 634 |

- Without a JIT, typed scalar code costs at most 5% and typed arrays are still a gain. Before phase 5 the interpreter cost was far higher (sum was 1494 → 2515).
- The tracing JIT does not compile typed-array operations inline and does not remove typed-local checks the way the function JIT does, which is why `sum` and `arrays` are slower there.

## WordPress

WordPress 7.1.5, twentytwentyfive theme, 60 seeded posts with comments, a private MariaDB instance, PHP built-in server. Milliseconds per request, `ab -c 1`, 200 requests × 3 rounds, median of the means. The WordPress source is not modified.

- **home**: front page.
- **post**: single post with comments.
- **compute**: a page whose shortcode runs a numeric plugin function (plain PHP with `int`/`float` signatures, no typed locals).

| Configuration | home | post | compute |
|---|---:|---:|---:|
| Stock, no opcache | 144.12 | 145.44 | 224.92 |
| Stock, opcache | 38.32 | 39.94 | 110.63 |
| Stock, opcache + tracing JIT | 32.11 | 33.45 | 105.16 |
| Stock, opcache + function JIT | 33.44 | 35.72 | 46.64 |
| Patched, opcache, switch off | 39.20 | 40.63 | 108.01 |
| Patched, function JIT, switch off | 33.29 | 35.30 | 44.93 |
| Native, no opcache | 148.85 | 153.94 | 224.97 |
| Native, opcache | 39.37 | 40.44 | 108.20 |
| Native, opcache + tracing JIT | 31.96 | 33.31 | 102.62 |
| Native, opcache + function JIT | 34.21 | 37.88 | 30.72 |
| Native, function JIT, plugin rewritten with typed locals | 34.43 | 36.82 | 29.62 |

"Native" means `-d zend.native_execution=1`. Every configuration returned the same page output as stock and logged no PHP errors.

What the numbers say:

- **Core pages do not change.** Stock and native differ by 1–2 ms on home and post. Two repeat runs at 300 requests put the post page between 35.9 and 39.0 ms across all four function-JIT configurations, with no consistent order between them, so the gap is noise.
- **The compute page gains about 35%** under the function JIT with only the switch (46.64 → 30.72 ms; repeats gave 46.06 → 32.83 and 45.74 → 29.75). Rewriting the plugin with typed locals adds about 1 ms more.
- **Without the function JIT the switch does nothing measurable**, which is expected: the gain comes from direct native calls, which exist only there.
- **One open point:** with no opcache at all, native mode measured 3–6% slower on core pages (home 144.12 → 148.85, post 145.44 → 153.94). This was a single run and was not investigated; it would matter only for setups that recompile every file on every request.
- **Why core is flat:** a front-page request loads 510 files and 3,348 user functions. WordPress code works on strings, arrays and objects, so no core function has the all-int/float signature a native version needs. Page time goes to string handling, hash tables and database I/O, which this work does not touch.

Raw output: [wp/results-wordpress.txt](wp/results-wordpress.txt).

## Where WordPress time goes (engine profile)

After the comparison above, the PHP process was sampled while serving the single-post page under the stock tracing JIT (10 s, 7,069 samples). Raw profiles: [wp/profile-tracing-jit.sample.txt](wp/profile-tracing-jit.sample.txt), [wp/profile-opcache.sample.txt](wp/profile-opcache.sample.txt).

| Share | Where |
|---:|---|
| 20.5% | Waiting on the database |
| 19.7% | Interpreter instructions and JIT helpers (calls, returns, property and array fetches) |
| 14.3% | Arrays: key lookup, copy-on-write copies, destruction |
| 12.2% | JIT-compiled PHP code |
| 11.4% | Everything else, no entry above 1% |
| 10.1% | Memory: allocate, free, copy, reference counting |
| 6.6% | File system calls (`file_exists`, reading `theme.json` and block files on every request) |
| 2.5% | String and regex functions |
| 2.4% | JSON decoding |

- **Strings are not the bottleneck**: string and regex functions are 2.5% of the request.
- **There is no hot spot.** The time is spread over hundreds of engine paths, none above about 3%. A 10% improvement to any one of them moves a page by 0.3% or less.
- Two targeted engine changes were tried and measured (CPU time per request, 400 requests, two rounds): skipping the lower-casing scan in function-name lookups, and answering `file_exists()` from the realpath cache. Neither moved the number (26.5–27.4 ms per request with or without them), so both were removed.
- About 27% of the request (database wait and file reads) is outside the PHP engine. A persistent object cache in WordPress addresses that part; an engine change cannot.

## Correctness

- PoC tests: 30/30 checks pass on debug and release builds (`tests/run.sh`). They compare interpreter, opcache, function JIT and tracing JIT output and cover the compile-error cases.
- PHP's own suites (Zend/tests, tests/lang, ext/opcache/tests) on the final debug build:

| Mode | Passed | Failed |
|---|---:|---:|
| Function JIT | 6,945 | 0 |
| Tracing JIT | 6,945 | 0 |
| Function JIT with `zend.native_execution=1` | 6,945 | 0 |
| Opcache, no JIT | 6,941 | 0 |
| Interpreter (Zend/tests and tests/lang only) | 5,870 | 0 |

The opcache-only run predates the last round of changes (phase 5 and the switch); the others ran on the final code.

- The fast path does not change results: on int overflow, division by zero, a pending timeout or a nearly exhausted C stack it bails out and the regular compiled function re-runs the call.

## Limits

- Typed locals: `int`, `float`, `bool` only, inside functions only. Writes through references, `foreach` and `global` bypass the type check. Not allowed in a function that contains `try` or `goto`.
- Typed arrays: fixed length; only `$a[$i]` reads and `$a[$i] = $v` writes. No compound assignment, no append, and the array cannot be passed, returned or copied (compile error).
- Direct native calls: plain functions only (no methods or closures), 1–6 by-value int/float parameters, int/float return, scalar-only bodies, calls only to other eligible functions in the same script, function JIT only, non-ZTS 64-bit.
- The fused interpreter instructions (5b) are disabled whenever a JIT buffer exists.
- Measured on one machine and one architecture (arm64).

## What would move real applications

WordPress shows where the remaining time is. In order of expected payoff:

1. Direct native calls for methods, more parameter kinds and cross-file calls, so that small helpers in real codebases qualify.
2. Typed arrays that can be passed and returned, plus a growable variant.
3. Tracing-JIT support for typed locals and typed arrays, to remove the two regressions.
4. Keeping native versions in opcache's shared memory so they are reused across requests.
5. String and hash-table fast paths. This is where WordPress spends its time, and it was out of scope here.

## How to run

```bash
# build (needs a recent bison, e.g. from Homebrew)
export PATH=/opt/homebrew/opt/bison/bin:$PATH
./buildconf && ./configure --disable-all --enable-cli --enable-opcache && make -j8

# a typed benchmark under the function JIT
sapi/cli/php -d opcache.enable_cli=1 -d opcache.jit=function -d opcache.jit_buffer_size=64M native-poc/bench/sieve.native.php

# any existing application, unmodified
sapi/cli/php -d zend.native_execution=1 -d opcache.enable_cli=1 -d opcache.jit=function -d opcache.jit_buffer_size=64M -S 127.0.0.1:8181 -t /path/to/site
```

- Benchmarks: `php native-poc/bench/run.php <stock-php> 5 <patched-php>`.
- Tests: `native-poc/tests/run.sh [path-to-php]`.
- WordPress: [wp/setup.sh](wp/setup.sh) builds the site and database, then [wp/bench.php](wp/bench.php) measures.
