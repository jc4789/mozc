# nbase — mozc の為の Nocturne の土台

<!--
SPDX-FileCopyrightText: Nocturne contributors

SPDX-License-Identifier: Apache-2.0
-->

mozc は Google Abseil を土台にしている。Nocturne へ移植する時、Abseil をそのまま持ち込む
理由が無い（POSIX を前提にした所があり、Nocturne の ABI と合わない）。だから同じ働きを
nbase として建て直した。**shim ではない**。ヘッダの名前も関数の名前も nbase の物で、
`absl/...` の名前は一つも無い。

- 全部 `namespace nbase`、C++23、`-fno-exceptions -fno-rtti` で組める。
- どのヘッダも単体で include できる（header-only）。`.cc` は無い。
- mozc の側は `absl::StrCat` → `nbase::str_cat` のように機械的に置き換える。

## 一覧

| ヘッダ | 引き受ける物 | 置き換える Abseil |
|---|---|---|
| `nbase/string.h` | str_cat / str_append / str_join / str_split / str_contains / str_replace_all / str_format / strip 一族 / clipped_substr / simple_atoi・simple_atod / ascii_* / bytes_to_hex_string / chex_escape / c_unescape / stringify_hook | `absl/strings/*`（str_cat, str_join, str_split, str_format, strip, escaping, numbers, ascii, match, string_view） |
| `nbase/span.h` | `span` / `make_span` / `make_const_span` / `first` / `last` / `drop_front` / `drop_back` | `absl/types/span.h` |
| `nbase/algorithm.h` | `c_*`（find / sort / contains / accumulate / make_heap …） | `absl/algorithm/container.h` |
| `nbase/status.h` | `status` / `status_or<T>` / 工場関数 / `errno_to_status` | `absl/status/status.h`, `statusor.h` |
| `nbase/log.h` | `LOG` / `VLOG` / `CHECK` / `DCHECK` / sink の登録 | `absl/log/log.h`, `check.h`, `vlog_is_on.h` |
| `nbase/hash.h` | `city_hash64` / `city_hash64_with_seed` / `city_fingerprint` | `absl/hash/internal/city.h` |
| `nbase/time.h` | `duration` / `time` / `civil_*` / `weekday` / `time_zone` / `format_time` / `parse_time` | `absl/time/*` |
| `nbase/random.h` | `bit_gen` / `uniform` / `bernoulli` / `poisson` | `absl/random/*` |
| `nbase/container.h` | `flat_hash_map` / `btree_map` / `fixed_array` / `inlined_vector` / `no_destructor` | `absl/container/*` |
| `nbase/functional.h` | `function_ref` / `any_invocable` / `cleanup` / `implicit_cast` / `wrap_unique` | `absl/functional/*`, `absl/memory/memory.h` |
| `nbase/sync.h` | `mutex` / `mutex_lock` / `condition` / `notification` / `call_once` | `absl/synchronization/*` |
| `nbase/flags.h` | `N_FLAG` / `get_flag` / `set_flag` / `flag_saver` / `parse_command_line` | `absl/flags/*` |

## Abseil との違い（全部）

正直に書く。**同じでない物は同じでないと書く**。移植の時に踏む所。

### string.h

1. **`str_cat` は `char` を受ける。** Abseil の `StrCat` は `AlphaNum(char) = delete` で
   受け取らない（`'x'` を繋ぐには `std::string(1, c)` と書く）。nbase は受ける。
   意図した拡張で、mozc の移植が楽になる。
2. **`str_split` の修飾は `skip_empty()` / `allow_empty()` / `skip_whitespace()` /
   `max_splits(n)` / `max_splits(区切り, n)` / `by_any_char(sv)` / `by_string(sv)`。**
   Abseil は `SkipEmpty()` など大文字始まりの型も受ける。nbase は小文字の関数だけ。
   書き換えは機械的（`SkipEmpty()` → `skip_empty()`）。
3. **`str_replace_all` は渡された順で左辺を選ぶ。** Abseil は `std::map` を受けると
   キーの辞書順で先に合う物を選ぶ。nbase は `initializer_list` の順。
   重なる左辺（"a" と "ab" の両方）を入れると結果が変わりうる。
   mozc の使い方（`ConvertExtraFormat` など）は重ならないので影響は無い。
4. **`str_format` は実行時に書式を検査する。** Abseil はコンパイル時に
   書式と引数の型を突き合わせ、合わなければコンパイルを通さない。nbase は
   通し、誤りがあれば `[nbase::str_format: 書式の誤り: ...]` という文字列を返す
   （例外を投げない為）。**コンパイル時の検査は無い。**
5. **`str_format` が扱う変換は `%d %i %u %s %c %x %X %o %g %G %e %E %f %F %p %v %%`。**
   位置指定（`%1$s`）、`*` の幅と精度、`%n` は扱わない。
   Abseil はこれらも扱う（`%1$s` と `*` は使える）。
6. **`float`/`double` の既定の桁は 6 桁有効数字（`%g` と同じ）。** Abseil の
   `SixDigitsToBuffer` と同じ結果になる事を、無作為な bit 列 2 万個で確かめた。
7. **`strip(sv, cutset)` は nbase の追加。** 今の Abseil には無い（昔あった）。
8. **`simple_atod` は溢れを「読めた」として無限大にする。** Abseil の `SimpleAtod` と同じ。
   `std::from_chars` は範囲外で値を書かないので、nbase は `long double` で読み直して
   向き（溢れか零への丸め落ちか）を決めている。
9. **ASCII の判定は ASCII の範囲だけ。** locale を見ない（Abseil も同じ）。

### span.h

10. **`span` は `std::span` の別名。** Abseil の `Span` は自前の型で、
    大きさの型や `at()` の振る舞いが細かく違う。nbase は std の物をそのまま使う。
11. **自由関数 `first(s, n)` / `last(s, n)` は nbase の追加で、範囲外を丸める。**
    Abseil の `Span::first()` はメンバーで、範囲外は契約違反（未定義）。
    nbase の自由関数は丸める。メンバーの `.first(n)` も std からそのまま使える
    （こちらは丸めない）。

### algorithm.h

12. **範囲を受ける版だけ。** Abseil の `c_*` は反復子を受ける版も持つ。nbase は範囲だけ。
    反復子で呼びたい所は `std::` を直接使う。

### status.h

13. **payload を持たない。** Abseil の `Status` は型付きの追加情報を持てる。
    nbase は code と message だけ。mozc は payload を使っていない。
14. **`raw_code()` を持つ。** mozc は `ExtendedErrorCode`（100 以上）を
    `static_cast<absl::StatusCode>(100)` として status に入れる。`code()` は範囲外を
    `k_unknown` に丸め、`raw_code()` は入った値のまま返す（Abseil と同じ）。
15. **`status_or<T>::value()` は中身が無い時、stderr に書いて `abort` する。**
    Abseil は例外を投げる（`-fno-exceptions` では落ちる）。nbase は落ちるだけ。
    呼ぶ前に `ok()` を見るのが約束。`value_or()` は落ちない。
16. **`status_or<void>` と `status_or<T&>` は使えない。** static_assert で止める。
    mozc はどちらも使っていない。
17. **`errno_to_status` の message は `"元の文: errno の数"`。** Abseil は
    `"元の文: strerror の文"`。Nocturne には `strerror` に当たる物が無いので数を書く。
    そもそも Nocturne に `errno` は無い（失敗は `N_ERR_*`）。この関数はホストで組む
    時（移植の途中の試験）の為にあり、Nocturne の上では使わない。
    `N_ERR_*` から status へ写す関数は、必要になった時に足す。

### log.h

18. **`LOG` は二つの形を受ける。** `LOG(INFO) << a << b;`（mozc の 742 箇所）と
    `LOG(INFO, "a=%d", a);`（45 箇所）。`VLOG` / `LOG_IF` / `CHECK` も同じ。
    Abseil の `LOG` は `<<` の形だけで、`LOG(INFO, "fmt", ...)` は無い（`absl::Format`
    を挟む）。nbase は両方受ける。
19. **`<<` の受け手は自前の追記型で、`std::ostream` ではない。** 数の書式は Abseil と
    同じ（整数は十進、`bool` は `"1"/"0"`、浮動小数は 6 桁有効数字）。
    但し `std::ostream` の `operator<<` しか持たない型（protobuf の message など）は
    そのまま流せる（薄い `streambuf` を経由する）。
20. **操作子は `std::endl` だけ。** `std::hex` / `std::setw` / `std::setprecision` などは
    無視される（Abseil は `std::ostream` なので効く）。mozc は LOG の中でこれらを
    使っていない（0 箇所）。
21. **接頭辞は `I file.cc:12] 本文` で、日時と thread id と PID を含まない。**
    Abseil は `I20260101 00:00:00.123456 12345 file.cc:12] 本文` の形で、日時・
    thread id・PID を入れる。nbase は入れない（時計は `nbase/time.h`、thread は
    利用側の持ち物なので、この層で決めない）。`log_entry` は重大度・file・line・本文を
    持ち、sink が自分で足せる。
22. **`VLOG(n)` は `n <= nbase::vlog_level()` の時に書く。** 詳しさは
    `nbase::set_vlog_level(int)` で入れる。**`--v` の旗は nbase に無い。**
    mozc の `base/vlog.cc` は `max(FLAGS_v, 設定の verbose_level)` を計算して
    `set_vlog_level()` へ入れる（起動時と、設定が変わった時）。
    **`--vmodule`（ファイルごとの詳しさ）は実装していない。**
23. **`FATAL` は sink にも渡してから `abort` する。** `CHECK` の失敗も同じ。
24. **`DCHECK` は `NDEBUG` で `while (false)` の後ろへ入る。** 中身は組み立つが
    実行されない（条件も引数も評価しない）。Abseil と同じ手掛かり。

### hash.h

25. **`city_hash64` は Abseil と bit 単位で同じ。** 算法は `absl/hash/internal/city.cc`
    の手順をそのまま写した。長さ 0〜10000 の 42 個の値が Abseil の実物と一致する事を
    確かめた。mozc の `hash_test.cc` の固定値（`""`、`"google"`、長い英文、seed 付き）も
    全部一致する。
26. **`absl::Hash<T>` / `absl::HashOf` は置かない。** Abseil の `absl::Hash` は版ごとに
    種が変わる一時的な物で、値を保存する用途を想定していない（Abseil 自身がそう書いている）。
    mozc が `HashOf` を使っている所（11 箇所）は `std::hash` か `city_hash64` へ置き換える。
    **値は同じにならない。** 保存している物（on-disk の指紋）は `city_hash64` を使う事。

### time.h

27. **`duration` と `time` は int64 のナノ秒一つで持つ。** Abseil は 128 bit（秒と 4 分の
    1 秒）で持つ。nbase が表せる範囲は 1678 年から 2262 年まで。mozc の用途には足りる。
28. **溢れは飽和する。** Abseil と同じ。落ちない。
29. **`weekday` は `monday=0 ... sunday=6`。** Abseil と同じ。**この順序は変えない**：
    `base/date_util.cc` が `static_cast<int>(GetWeekday(day))` で
    `{"月","火","水","木","金","土","日"}` を引いている。
30. **`civil_*` の正規化は Abseil と同じ。** `CivilDay(2026,2,30)` は 3 月 2 日、
    `CivilDay(2026,13,1)` は 2027 年 1 月 1 日、`CivilDay + 1` は月を跨ぐ。
31. **`civil_second` はナノ秒を持たない。** Abseil の `CivilSecond` も持たない
    （`CivilTime` は秒まで）。nbase も同じ。
32. **`local_time_zone()` は UTC を返す。** Nocturne には時間帯の表（tz database）が
    まだ無い為。OS の側には用意がある（`nocturne.h` の `n_time_zone_user()` /
    `n_time_zone_find()` / `n_time_zone_offset()`）。繋ぐ時は `time_zone::offset_of()` の
    一箇所を差し替えれば済む。**今は地域の時刻にならない。**
33. **`format_time` が扱う物は `%Y %m %d %e %H %M %S %A %a %B %b %j %p %%` と
    `%-m %-d %-H %-M %-S`（0 詰めしない）と `%Ez %E*S`（RFC3339 の為）。**
    それ以外（`%z %Z %c %x %X %y %C %D %F %R %T %r %s %u %U %V %W %w %k %l %n %t`）は
    **そのまま（`%` と文字を）書く**。Abseil は空にする。mozc が使う物だけを扱う方針。
34. **`parse_time` は RFC3339 だけ。** mozc の `ParseTime` の呼び出しは 1 箇所で、
    使う書式は `RFC3339_full` だけ。Abseil は任意の書式を読める。
35. **`rfc3339_full` と `rfc3339_sec` は nbase の物。** 中身は同じ形の書式文字列。

### random.h

36. **Abseil と値が同じにならない。** 算法は xoshiro256**（自前で選んだ）。
    Abseil は別の算法（PCG 系）。mozc で乱数の値そのものが焼き付いている所は無い
    （試験は種を固定して「同じ種なら同じ列」を見るだけ）。**同じ種なら同じ列**になる事は
    約束する。
37. **`uniform(gen, lo, hi)` は閉区間 `[lo, hi]`。** 整数では Abseil と同じ。
    実数では半開区間 `[lo, hi)`（Abseil と同じ）。
38. **`poisson` の算法は Knuth（平均が小さい時）と正規近似（30 以上）。**
    Abseil はもっと凝った物を使う。値の分布は同じだが、列は違う。

### container.h

39. **`flat_hash_map` は `std::unordered_map` の別名。** Abseil の `flat_hash_map` は
    「全部を一つの列に持ち、走査が速い」物で、`std::unordered_map` はノードを持つ。
    だから**性能の性質が違う**（Abseil の方が速く、メモリの使い方も違う）。
    順序を当てにしている所は無いか、あるなら `btree_map`（順序あり）へ直す。
40. **`btree_map` は `std::map` の別名。** 順序は同じ（辞書順）。中身が違う
    （B 木と赤黒木）ので性能の性質が違う。**順序を当てにしている所は同じように動く。**
41. **`fixed_array<T, N>` の `N` は「中に持つ目安」で、大きさではない。**
    Abseil と同じ。だから `fixed_array<uint32_t,1> x = {};` の大きさは **0** になる
    （実物を動かして確かめた）。`fixed_array<T> b(10)` は大きさ 10。
    nbase は中に持たない（`std::unique_ptr<T[]>` に確保する）ので、
    **小さい時に確保しない性質は失われる。**
42. **`fixed_array` の代入は無い。** 大きさが変わらないのが約束（Abseil も delete）。
43. **`inlined_vector<T, N>` は `std::vector` の別名。** `N` は受けるが意味を持たない。
    **小さい時に中に持つ性質は失われる。**
44. **`no_destructor<T>` は T の落とし手を呼ばない。** Abseil と同じ。
    `constinit` で作れ、`friend class nbase::no_destructor<T>;` で受けられる。

### functional.h

45. **`function_ref` は所有しない。** Abseil と同じ。指す先の寿命は呼ぶ側の責任。
46. **`any_invocable` は `std::move_only_function` の別名。** Abseil の `AnyInvocable` と
    同じ働き（move だけの物も入る）。細かい制約（呼び方の const 性など）が違う。
47. **`cleanup` は move すると元が走らない。** 二重に走らせない為。Abseil と同じ。
48. **`implicit_cast<T>(x)` は暗黙に変換できる時だけ通る。** Abseil と同じ意図。

### sync.h

49. **中身は `std::mutex` / `std::shared_mutex` / `std::condition_variable`。**
    Abseil の `Mutex` は自前の実装で、条件待ちを鍵に結び付ける仕掛けを持つ。
    **性能の性質が違う**（Abseil の方が速い）。
50. **`mutex_lock(&m, condition)` は「回りながら待つ」（`yield` して掛け直す）。**
    Abseil は条件変数で眠る。nbase は眠らないので、**長く待つ所では CPU を使う**。
    mozc の使い方（すぐ成り立つか、別の thread がすぐ値を入れる）には足りる。
51. **`notification` は一度知らせたら、後から待つ側もすぐ返る。** Abseil と同じ。
52. **`mutex` は再入できない。** Abseil と同じ（二度掛けると止まる）。

### flags.h

53. **旗は型ごとの入れ物をそのまま持つ（型消去しない）。** Abseil は型消去した内部表現を
    持つ。nbase の方が単純で速いが、**`absl::flags_internal` の口は無い**。
    mozc の `base/init_mozc.cc` は `absl::flags_internal::ParseCommandLineImpl` を
    直接呼んでいる。ここは `nbase::parse_command_line` へ直す（`kIgnoreUsage` に
    当たる物は無い。nbase は `--help` を扱わない）。
54. **`parse_command_line` は `--name=value`、`--name value`、`--noflag`、`--flag`（bool）
    を受ける。** 知らない旗は**無視する**（Abseil と同じ）。`--` の後は旗として読まない。
55. **読めない値は、その旗を変えずに捨てる（`parse_command_line` は bool を返さない）。**
    Abseil は落ちる。**値が壊れている事に気付けない**ので、起動の時に
    `set_flag_by_name` の戻り値を見る事もできる。
56. **`flag_saver` は全部の旗の値を覚えて戻す。** Abseil と同じ考え方。
57. **`--help` を扱わない。** `list_flags()` で一覧は取れるが、`--help` で自動的に
    出したりはしない。mozc は `kIgnoreUsage` で抑制しているので実害は無い。
58. **`std::optional<uint32_t>` の旗は受けない。** mozc に 1 箇所ある
    （`session_handler_stress_test.cc` の `random_seed`）。試験の為の物なので、
    移植の時に `uint32_t` と「未設定を表す番兵」に直すか、`std::optional` の
    読み書きを `flag_codec` に足す。

### その他

59. **`nbase::time` は C の `time()` と同じ名前。** `using namespace nbase;` をした
    翻訳単位で `time` と書くと曖昧になる。mozc は `absl::Time` と必ず修飾して書くので
    実害は無いが、`using namespace` はしない方がよい。
60. **`nbase::internal` は内部。** 外から使わない。名前は予告なく変わる。

## 試験

`src/nbase/test/` に gtest を使わない小さな試験の土台と、ヘッダごとの試験がある。

```
clang++ -std=c++23 -fno-exceptions -fno-rtti -Wall -Wextra -pthread -I src \
    -o /tmp/nbase_test src/nbase/test/*.cc
/tmp/nbase_test
```

`-pthread` は `sync.h` の試験が thread を使う為に要る。
`-DNDEBUG` を足すと、`DCHECK` が消える側の振る舞いも確かめられる
（同じ試験が両方で通る）。

期待値の出どころは、Abseil の実物（`~/Nocturne-OS/local/v8-deps/abseil-cpp`）を
組んで動かして得た値。特に：

- `city_hash64` の 42 個の値（長さ 0〜10000）と mozc の固定値 6 個 → 一致を確認済み。
- `str_cat` の数の書式（無作為な bit 列 2 万個で `std::to_chars(general, 6)` と一致）。
- `str_split` の修飾の組み合わせ、`str_format` の幅・精度・旗。
- `civil_*` の正規化、`weekday` の順序、`format_time` の出力文字列。
- `duration` / `time` の丸めの向き（負でどちらへ落ちるか）。