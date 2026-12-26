# Darwin RCC Benchmark Results

_Generated: December 2026_

| Compiler  | Compile (ms) | Execute (ms) | Total (ms) | Spread |
| :-------- | -----------: | -----------: | ---------: | -----: |
| RCC       |           51 |          772 |        823 |    43% |
| RCC -O1   |           51 |          761 |        812 |   119% |
| RCC -O2   |           40 |          446 |        486 |    40% |
| RCC -O3   |           49 |          464 |        513 |    24% |
| TCC       |           38 |          758 |        796 |   115% |
| GCC -O0   |           90 |          616 |        706 |    64% |
| GCC -O2   |          135 |          346 |        481 |    97% |
| Clang -O0 |          106 |          577 |        683 |    31% |
| Clang -O2 |          138 |          353 |        491 |    36% |

## Are-We-Fast-Yet Suite (14 benchmarks)

| Compiler  | Compile (ms) | Execute (ms) | Total (ms) | Spread |
| :-------- | -----------: | -----------: | ---------: | -----: |
| RCC       |          192 |         6718 |       6910 |    50% |
| RCC -O1   |          227 |         5759 |       5986 |    22% |
| RCC -O2   |          259 |         2804 |       3063 |    88% |
| RCC -O3   |          192 |         3234 |       3426 |    28% |
| TCC       |          144 |         5602 |       5746 |   134% |
| GCC -O0   |          605 |         4331 |       4936 |    49% |
| GCC -O2   |         1200 |         2358 |       3558 |    42% |
| Clang -O0 |          827 |         4594 |       5421 |    31% |
| Clang -O2 |         1195 |         2596 |       3791 |    28% |

## RCC Substep Timing

```
RCC:
  preprocess  bench.c       :    745 us
  parse       bench.c       :    154 us
  typecheck   bench.c       :      4 us
  codegen     bench.c       :    187 us
  link        bench_rcc     :  26139 us

RCC -O1:
  preprocess  bench.c       :    592 us
  parse       bench.c       :    165 us
  typecheck   bench.c       :      4 us
  opt         bench.c       :     52 us
  codegen     bench.c       :    140 us
  link        bench_o1      :  24905 us

RCC -O2:
  preprocess  bench.c       :    587 us
  parse       bench.c       :    164 us
  typecheck   bench.c       :      4 us
  opt         bench.c       :     55 us
  codegen     bench.c       :   1535 us
  link        bench_o2      :  25184 us

RCC -O3:
  preprocess  bench.c       :    624 us
  parse       bench.c       :    155 us
  typecheck   bench.c       :      4 us
  opt         bench.c       :     50 us
  codegen     bench.c       :   1651 us
  link        bench_o3      :  26118 us
```

## RCC Substep Timing -- sqlite3.c

```
RCC:
  preprocess  sqlite3.c     : 243062 us
  parse       sqlite3.c     : 128275 us
  typecheck   sqlite3.c     :  25973 us
  codegen     sqlite3.c     : 234007 us
  link        sqlite3.so    :  48215 us

RCC -O1:
  preprocess  sqlite3.c     : 263753 us
  parse       sqlite3.c     :  71068 us
  typecheck   sqlite3.c     :  18042 us
  opt         sqlite3.c     :  55319 us
  codegen     sqlite3.c     : 139295 us
  link        sqlite3.so    :  40708 us

RCC -O2:
  preprocess  sqlite3.c     : 288370 us
  parse       sqlite3.c     :  71252 us
  typecheck   sqlite3.c     :  13068 us
  opt         sqlite3.c     :  59662 us
  codegen     sqlite3.c     : 1039123 us
  link        sqlite3.so    :  30193 us

RCC -O3:
  preprocess  sqlite3.c     : 268399 us
  parse       sqlite3.c     :  73370 us
  typecheck   sqlite3.c     :  15515 us
  opt         sqlite3.c     :  69165 us
  codegen     sqlite3.c     : 1194093 us
  link        sqlite3.so    :  39081 us
```

## Large File Compile-Only (sqlite3.c)

| Compiler  | Compile (ms) | Spread |
| :-------- | -----------: | -----: |
| RCC       |       879 ms |    52% |
| RCC -O1   |       808 ms |     2% |
| RCC -O2   |      1982 ms |     2% |
| RCC -O3   |      2016 ms |     0% |
| TCC       |       178 ms |     0% |
| GCC -O0   |      1381 ms |     6% |
| GCC -O2   |     12387 ms |    17% |
| Clang -O0 |      1242 ms |     5% |
| Clang -O2 |     12842 ms |     3% |
