// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// random.h・container.h・functional.h・sync.h・flags.h の試験。
//
// 期待値の出どころ：
//  - 乱数：Abseil と値は合わせない（上に書いた）。同じ種なら同じ列になる事だけを見る。
//  - 容器：Abseil の実物を動かして確かめた振る舞い（FixedArray の = {} は大きさ 0、
//    (3) は 3 で中身は初期化されない、など）をそのまま期待値にしている。
//  - 同期：動く事と、二重に走らない事。
//  - 旗：三つの形（--name=value、--name value、--noflag）が読める事。
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "nbase/container.h"
#include "nbase/flags.h"
#include "nbase/functional.h"
#include "nbase/random.h"
#include "nbase/sync.h"
#include "nbase/test/harness.h"

namespace {

// ---------------------------------------------------------------------------
// random
// ---------------------------------------------------------------------------

NBASE_TEST(random_deterministic_from_seed) {
  nbase::bit_gen a(42);
  nbase::bit_gen b(42);
  // 同じ種なら、同じ列。
  for (int i = 0; i < 100; ++i) NBASE_EXPECT_EQ(a(), b());
  // 種が違えば違う列。
  nbase::bit_gen c(43);
  nbase::bit_gen d(42);
  NBASE_EXPECT_NE(c(), d());
  // 種を入れ直すと最初から。
  nbase::bit_gen e(42);
  const uint64_t first = e();
  e.seed_from(42);
  NBASE_EXPECT_EQ(e(), first);
}

NBASE_TEST(random_bit_gen_interface) {
  // std の分布に渡せる形（min/max/result_type）。
  NBASE_EXPECT_EQ(nbase::bit_gen::min(), static_cast<uint64_t>(0));
  NBASE_EXPECT_EQ(nbase::bit_gen::max(), UINT64_MAX);
  nbase::bit_gen gen(7);
  std::uniform_int_distribution<int> dist(1, 6);
  for (int i = 0; i < 50; ++i) {
    const int v = dist(gen);
    NBASE_EXPECT_TRUE(v >= 1 && v <= 6);
  }
}

NBASE_TEST(random_uniform_integer_bounds) {
  nbase::bit_gen gen(11);
  // 閉区間 [0, 5] の全部が出て、外は出ない。
  bool seen[6] = {};
  for (int i = 0; i < 5000; ++i) {
    const int v = nbase::uniform(gen, 0, 5);
    NBASE_EXPECT_TRUE(v >= 0 && v <= 5);
    if (v >= 0 && v <= 5) seen[v] = true;
  }
  for (int i = 0; i < 6; ++i) NBASE_EXPECT_TRUE(seen[i]);
  // lo == hi なら必ず lo。
  NBASE_EXPECT_EQ(nbase::uniform(gen, 7, 7), 7);
  // 負の範囲。
  for (int i = 0; i < 100; ++i) {
    const int v = nbase::uniform(gen, -3, -1);
    NBASE_EXPECT_TRUE(v >= -3 && v <= -1);
  }
}

NBASE_TEST(random_uniform_distribution_is_flat) {
  // 6 つの箱に 6 万回。偏りが 5% 以内なら一様と見なす。
  nbase::bit_gen gen(99);
  int counts[6] = {};
  constexpr int kRounds = 60000;
  for (int i = 0; i < kRounds; ++i) ++counts[nbase::uniform(gen, 0, 5)];
  const int expected = kRounds / 6;
  for (int i = 0; i < 6; ++i) {
    const int diff = counts[i] > expected ? counts[i] - expected : expected - counts[i];
    NBASE_EXPECT_TRUE(diff < expected / 20);
  }
}

NBASE_TEST(random_uniform_real) {
  nbase::bit_gen gen(5);
  double sum = 0;
  for (int i = 0; i < 10000; ++i) {
    const double v = nbase::uniform(gen, 0.0, 1.0);
    NBASE_EXPECT_TRUE(v >= 0.0 && v < 1.0);
    sum += v;
  }
  // 平均は 0.5 の近く。
  NBASE_EXPECT_TRUE(sum / 10000 > 0.48 && sum / 10000 < 0.52);
}

NBASE_TEST(random_bernoulli) {
  nbase::bit_gen gen(3);
  int trues = 0;
  for (int i = 0; i < 10000; ++i) trues += nbase::bernoulli(gen, 0.25) ? 1 : 0;
  // 0.25 の近く（±3%）。
  NBASE_EXPECT_TRUE(trues > 2200 && trues < 2800);
  // 端は必ず決まった値。
  NBASE_EXPECT_FALSE(nbase::bernoulli(gen, 0.0));
  NBASE_EXPECT_TRUE(nbase::bernoulli(gen, 1.0));
}

NBASE_TEST(random_poisson) {
  nbase::bit_gen gen(17);
  // 平均 3 のポアソン。0 以上で、平均が 3 の近く。
  double sum = 0;
  for (int i = 0; i < 5000; ++i) {
    const int v = nbase::poisson(gen, 3.0);
    NBASE_EXPECT_TRUE(v >= 0);
    sum += v;
  }
  NBASE_EXPECT_TRUE(sum / 5000 > 2.7 && sum / 5000 < 3.3);
  // 平均 0 なら必ず 0。
  NBASE_EXPECT_EQ(nbase::poisson(gen, 0.0), 0);
}

// ---------------------------------------------------------------------------
// container
// ---------------------------------------------------------------------------

NBASE_TEST(container_aliases_work) {
  nbase::flat_hash_map<std::string, int> m;
  m["b"] = 2;
  m["a"] = 1;
  NBASE_EXPECT_EQ(m.size(), static_cast<size_t>(2));
  NBASE_EXPECT_EQ(m["a"], 1);

  nbase::flat_hash_set<int> s;
  s.insert(3);
  s.insert(3);
  NBASE_EXPECT_EQ(s.size(), static_cast<size_t>(1));

  // btree 系は順序を持つ（std::map と同じ）。
  nbase::btree_set<int> ordered{3, 1, 2};
  NBASE_EXPECT_EQ(*ordered.begin(), 1);
  std::vector<int> as_list(ordered.begin(), ordered.end());
  NBASE_EXPECT_EQ(as_list.size(), static_cast<size_t>(3));
  NBASE_EXPECT_EQ(as_list[0], 1);
  NBASE_EXPECT_EQ(as_list[2], 3);

  nbase::btree_map<std::string, int> bm;
  bm["z"] = 26;
  bm["a"] = 1;
  NBASE_EXPECT_EQ(bm.begin()->first, std::string("a"));

  // multimap は同じ鍵を複数持てる。
  nbase::btree_multimap<int, int> mm;
  mm.emplace(1, 10);
  mm.emplace(1, 20);
  NBASE_EXPECT_EQ(mm.size(), static_cast<size_t>(2));
}

// Abseil の FixedArray の振る舞い（実物を動かして確かめた）。
NBASE_TEST(fixed_array_matches_absl) {
  // = {} は大きさ 0（N は「中に持つ目安」で、大きさではない）。
  nbase::fixed_array<uint32_t, 1> a = {};
  NBASE_EXPECT_EQ(a.size(), static_cast<size_t>(0));
  NBASE_EXPECT_TRUE(a.empty());

  // 大きさを指定した物。
  nbase::fixed_array<char> b(10);
  NBASE_EXPECT_EQ(b.size(), static_cast<size_t>(10));
  NBASE_EXPECT_FALSE(b.empty());
  // 中身を書ける（自明な型は初期化されないが、書けば読める）。
  for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<char>('a' + i);
  NBASE_EXPECT_EQ(b[0], 'a');
  NBASE_EXPECT_EQ(b[9], 'j');
  NBASE_EXPECT_EQ(b.back(), 'j');

  // N を指定しても、大きさを指定すればその大きさ。
  nbase::fixed_array<unsigned, 1> c(3);
  NBASE_EXPECT_EQ(c.size(), static_cast<size_t>(3));

  // 範囲から。
  std::vector<int> src{1, 2, 3};
  nbase::fixed_array<int> d(src.begin(), src.end());
  NBASE_EXPECT_EQ(d.size(), static_cast<size_t>(3));
  NBASE_EXPECT_EQ(d[2], 3);

  // 初期化子リストから（空でない）。
  nbase::fixed_array<int> e{4, 5};
  NBASE_EXPECT_EQ(e.size(), static_cast<size_t>(2));
  NBASE_EXPECT_EQ(e.front(), 4);
}

NBASE_TEST(inlined_vector_works) {
  nbase::inlined_vector<int, 4> v;
  v.push_back(1);
  v.push_back(2);
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(2));
  NBASE_EXPECT_EQ(v[1], 2);
  // 中に持つ数を越えても動く。
  for (int i = 0; i < 100; ++i) v.push_back(i);
  NBASE_EXPECT_EQ(v.size(), static_cast<size_t>(102));
}

NBASE_TEST(no_destructor_basics) {
  // T の落とし手を呼ばない。
  static int destroyed = 0;
  struct tracked {
    int value = 7;
    ~tracked() { ++destroyed; }
  };
  {
    nbase::no_destructor<tracked> holder;
    NBASE_EXPECT_EQ(holder->value, 7);
    (*holder).value = 9;
    NBASE_EXPECT_EQ(holder.get()->value, 9);
  }
  // 範囲を抜けても落とし手は呼ばれていない。
  NBASE_EXPECT_EQ(destroyed, 0);
}

NBASE_TEST(no_destructor_with_arguments) {
  static nbase::no_destructor<std::string> holder(std::in_place, "hello");
  NBASE_EXPECT_STREQ(*holder, "hello");
  NBASE_EXPECT_EQ(holder->size(), static_cast<size_t>(5));
}

// friend class nbase::no_destructor<T> の形が通る事（mozc の書き方）。
namespace {
class friendly {
  // mozc の config/character_form_manager.h と同じ形。
  friend class nbase::no_destructor<friendly>;

 private:
  friendly() = default;
  int secret_ = 42;

 public:
  int secret() const { return secret_; }
};
}  // namespace

NBASE_TEST(no_destructor_supports_friend) {
  static nbase::no_destructor<friendly> holder;
  NBASE_EXPECT_EQ(holder->secret(), 42);
}

// ---------------------------------------------------------------------------
// functional
// ---------------------------------------------------------------------------

NBASE_TEST(function_ref_calls) {
  const auto add = [](int a, int b) { return a + b; };
  nbase::function_ref<int(int, int)> f = add;
  NBASE_EXPECT_EQ(f(2, 3), 5);

  // 状態を持つ関数も指せる（所有はしない）。
  int counter = 0;
  const auto increment = [&counter] { ++counter; };
  nbase::function_ref<void()> g = increment;
  g();
  g();
  NBASE_EXPECT_EQ(counter, 2);

  // 空の時は false。
  nbase::function_ref<void()> empty;
  NBASE_EXPECT_FALSE(static_cast<bool>(empty));
  NBASE_EXPECT_TRUE(static_cast<bool>(g));
}

NBASE_TEST(any_invocable_holds_move_only) {
  // move だけの物（unique_ptr を掴んだ lambda）を入れられる。
  auto ptr = std::make_unique<int>(5);
  nbase::any_invocable<int()> f = [p = std::move(ptr)] { return *p; };
  NBASE_EXPECT_EQ(f(), 5);
  // move できる。
  nbase::any_invocable<int()> g = std::move(f);
  NBASE_EXPECT_EQ(g(), 5);
}

NBASE_TEST(cleanup_runs_once) {
  int runs = 0;
  {
    auto guard = nbase::make_cleanup([&runs] { ++runs; });
    NBASE_EXPECT_EQ(runs, 0);
  }
  NBASE_EXPECT_EQ(runs, 1);
}

NBASE_TEST(cleanup_cancel) {
  int runs = 0;
  {
    auto guard = nbase::make_cleanup([&runs] { ++runs; });
    guard.cancel();
  }
  NBASE_EXPECT_EQ(runs, 0);
}

NBASE_TEST(cleanup_move_runs_once) {
  int runs = 0;
  {
    auto first = nbase::make_cleanup([&runs] { ++runs; });
    auto second = std::move(first);
    // 移した先だけが走る。
  }
  NBASE_EXPECT_EQ(runs, 1);
}

NBASE_TEST(implicit_cast_and_wrap_unique) {
  // 暗黙に変換できる物だけ。
  const int64_t wide = nbase::implicit_cast<int64_t>(42);
  NBASE_EXPECT_EQ(wide, 42LL);
  const double d = nbase::implicit_cast<double>(1);  // int → double は暗黙
  NBASE_EXPECT_EQ(d, 1.0);

  const std::unique_ptr<int> p = nbase::wrap_unique(new int(7));
  NBASE_EXPECT_EQ(*p, 7);
  NBASE_EXPECT_TRUE(p != nullptr);
}

// ---------------------------------------------------------------------------
// sync
// ---------------------------------------------------------------------------

NBASE_TEST(mutex_lock_works) {
  nbase::mutex m;
  int value = 0;
  {
    nbase::mutex_lock lock(&m);
    value = 1;
  }
  NBASE_EXPECT_EQ(value, 1);
  // 外した後、もう一度掛けられる（再入できないので、これが確かめになる）。
  {
    nbase::mutex_lock lock(&m);
    value = 2;
  }
  NBASE_EXPECT_EQ(value, 2);
}

NBASE_TEST(shared_mutex_readers_and_writers) {
  nbase::shared_mutex m;
  int value = 0;
  {
    nbase::writer_mutex_lock lock(&m);
    value = 5;
  }
  {
    nbase::reader_mutex_lock lock(&m);
    NBASE_EXPECT_EQ(value, 5);
  }
  {
    nbase::writer_mutex_lock lock(&m);
    value = 6;
  }
  NBASE_EXPECT_EQ(value, 6);
}

NBASE_TEST(mutex_lock_with_condition) {
  // mozc の base/thread.h と同じ形。
  nbase::mutex m;
  bool ready = false;
  std::thread producer([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    nbase::mutex_lock lock(&m);
    ready = true;
  });
  {
    nbase::mutex_lock lock(
        &m, nbase::condition(+[](bool* flag) { return *flag; }, &ready));
    NBASE_EXPECT_TRUE(ready);
  }
  producer.join();
}

NBASE_TEST(notification_works) {
  nbase::notification n;
  NBASE_EXPECT_FALSE(n.has_been_notified());
  std::thread notifier([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    n.notify();
  });
  n.wait_for_notification();
  notifier.join();
  NBASE_EXPECT_TRUE(n.has_been_notified());
}

NBASE_TEST(notification_notified_before_wait) {
  // 先に知らせても、後から待つ側はすぐ返る。
  nbase::notification n;
  n.notify();
  NBASE_EXPECT_TRUE(n.has_been_notified());
  n.wait_for_notification();  // 止まらない
  NBASE_EXPECT_TRUE(n.has_been_notified());
}

NBASE_TEST(call_once_runs_once) {
  nbase::once_flag flag;
  int calls = 0;
  const auto work = [&calls] { ++calls; };
  nbase::call_once(flag, work);
  nbase::call_once(flag, work);
  nbase::call_once(flag, work);
  NBASE_EXPECT_EQ(calls, 1);
}

// ---------------------------------------------------------------------------
// flags
// ---------------------------------------------------------------------------
// 旗は翻訳単位ごとに置く。ここで宣言して、下の試験で使う。

N_FLAG(int32_t, test_max_size, 100, "max sessions for the test");
N_FLAG(bool, test_use_history, true, "use history for the test");
N_FLAG(std::string, test_log_dir, "", "log directory for the test");
N_FLAG(double, test_ratio, 0.5, "ratio for the test");

NBASE_TEST(flags_defaults_and_access) {
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 100);
  NBASE_EXPECT_TRUE(nbase::get_flag(FLAGS_test_use_history));
  NBASE_EXPECT_STREQ(nbase::get_flag(FLAGS_test_log_dir), "");
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_ratio), 0.5);

  nbase::set_flag(FLAGS_test_max_size, 200);
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 200);
  nbase::set_flag(FLAGS_test_max_size, 100);  // 戻す
}

NBASE_TEST(flags_parse_all_forms) {
  const char* argv[] = {"prog",          "--test_max_size=250",
                        "--notest_use_history", "--test_log_dir", "/tmp/logs",
                        "--test_ratio=0.75", "positional"};
  const int argc = static_cast<int>(sizeof(argv) / sizeof(argv[0]));
  const std::vector<std::string> rest =
      nbase::parse_command_line(argc, const_cast<char**>(argv));

  // --name=value
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 250);
  // --noflag（bool）
  NBASE_EXPECT_FALSE(nbase::get_flag(FLAGS_test_use_history));
  // --name value
  NBASE_EXPECT_STREQ(nbase::get_flag(FLAGS_test_log_dir), "/tmp/logs");
  // 実数
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_ratio), 0.75);
  // 旗でない引数は残る。
  NBASE_EXPECT_EQ(rest.size(), static_cast<size_t>(1));
  NBASE_EXPECT_STREQ(rest[0], "positional");
}

NBASE_TEST(flags_ignore_unknown) {
  const char* argv[] = {"prog", "--not_a_real_flag=1", "--test_max_size=300"};
  const int argc = static_cast<int>(sizeof(argv) / sizeof(argv[0]));
  const std::vector<std::string> rest =
      nbase::parse_command_line(argc, const_cast<char**>(argv));
  // 知らない旗は無視する（エラーにしない。Abseil と同じ）。
  NBASE_EXPECT_EQ(rest.size(), static_cast<size_t>(0));
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 300);
}

NBASE_TEST(flags_double_dash_stops_parsing) {
  const char* argv[] = {"prog", "--", "--test_max_size=999", "positional"};
  const int argc = static_cast<int>(sizeof(argv) / sizeof(argv[0]));
  const std::vector<std::string> rest =
      nbase::parse_command_line(argc, const_cast<char**>(argv));
  // -- の後は旗として読まない。
  NBASE_EXPECT_NE(nbase::get_flag(FLAGS_test_max_size), 999);
  NBASE_EXPECT_EQ(rest.size(), static_cast<size_t>(2));
}

NBASE_TEST(flags_bool_bare_flag_means_true) {
  nbase::set_flag(FLAGS_test_use_history, false);
  const char* argv[] = {"prog", "--test_use_history"};
  const int argc = static_cast<int>(sizeof(argv) / sizeof(argv[0]));
  nbase::parse_command_line(argc, const_cast<char**>(argv));
  NBASE_EXPECT_TRUE(nbase::get_flag(FLAGS_test_use_history));
}

NBASE_TEST(flags_saver_restores) {
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 300);
  {
    nbase::flag_saver saver;
    nbase::set_flag(FLAGS_test_max_size, 999);
    NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 999);
  }
  // 範囲を抜けると元へ戻る。
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 300);
}

NBASE_TEST(flags_by_name_and_listing) {
  NBASE_EXPECT_TRUE(nbase::has_flag("test_max_size"));
  NBASE_EXPECT_FALSE(nbase::has_flag("no_such_flag_name"));
  // 名前から値を書ける。
  NBASE_EXPECT_TRUE(nbase::set_flag_by_name("test_max_size", "123"));
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 123);
  nbase::set_flag(FLAGS_test_max_size, 300);
  // 読めない値は false（値は変わらない）。
  NBASE_EXPECT_FALSE(nbase::set_flag_by_name("test_max_size", "not a number"));
  NBASE_EXPECT_EQ(nbase::get_flag(FLAGS_test_max_size), 300);
  // 一覧に名前が出る。
  const std::vector<std::string> flags = nbase::list_flags();
  NBASE_EXPECT_TRUE(flags.size() >= 4);
  bool found = false;
  for (const std::string& line : flags) {
    if (line.find("--test_max_size") != std::string::npos) found = true;
  }
  NBASE_EXPECT_TRUE(found);
}

}  // namespace