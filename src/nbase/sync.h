// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0

// 同期。Abseil の absl/synchronization/mutex.h・notification.h・call_once.h に当たる。
//
// この見出しが引き受けるのは四つ：
//  1. mutex / mutex_lock / reader_mutex_lock / writer_mutex_lock … 鍵
//  2. condition … 条件が成り立つまで待つ（Abseil の absl::Condition に当たる）
//  3. notification … 一度だけ知らせる（待つ側は全員起きる）
//  4. once_flag / call_once … 一度だけ走らせる
//
// 決めた事：
//  - 中身は std の物（std::mutex・std::shared_mutex・std::condition_variable）にする。
//    Abseil の mutex は自前の実装で、条件待ち（Condition）を鍵に結び付ける口を持つ。
//    nbase はその口を condition 型で受けるが、中では std::condition_variable を使う。
//    性能の性質は Abseil と違う（Abseil の方が速い）。README に書いた。
//  - mutex は再入できない（Abseil の Mutex と同じ。二度掛けると止まる）。
//  - condition は「述語」と「その引数」を持つ。mozc は
//      absl::MutexLock lock(&mutex, absl::Condition(+[](std::optional<R>* v) {
//        return v->has_value();
//      }, &value));
//    の形で書く（base/thread.h）。この形を受ける。
//  - 例外を使わない。待つ所は、条件が成り立つまで素直に回す。
#pragma once

#include <atomic>
#include <functional>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>

// 鍵の印（NBASE_GUARDED_BY など）を使う source が、sync.h だけを読んで済むようにする。
#include "nbase/attributes.h"
#include <utility>

namespace nbase {

// ---------------------------------------------------------------------------
// mutex
// ---------------------------------------------------------------------------
// 鍵。再入できない。
//
// Abseil の Mutex に当たるが、中身は std::mutex。だから:
//  - lock() / unlock() / try_lock() を持つ。
//  - condition と組み合わせて待てる（下の mutex_lock を見よ）。
class mutex {
 public:
  mutex() = default;
  // Abseil の形（Mutex m(absl::kConstInit)）を受ける。Nocturne では std::mutex が constinit で
  // 組めるので、印は要らないが、呼ぶ側の書き方を変えない為に受ける。
  explicit constexpr mutex(const_init_token) noexcept {}
  explicit mutex(const mutex&) = delete;
  mutex& operator=(const mutex&) = delete;

  void lock() { inner_.lock(); }
  void unlock() { inner_.unlock(); }
  bool try_lock() { return inner_.try_lock(); }

  // condition が待つ為の口。外には出さない（nbase の中だけが使う）。
  std::mutex& native_handle() { return inner_; }

 private:
  std::mutex inner_;
};

// 読む側と書く側を分ける鍵。Abseil の absl::Mutex の reader/writer の口に当たる。
class shared_mutex {
 public:
  shared_mutex() = default;
  shared_mutex(const shared_mutex&) = delete;
  shared_mutex& operator=(const shared_mutex&) = delete;

  void lock() { inner_.lock(); }
  void unlock() { inner_.unlock(); }
  void lock_shared() { inner_.lock_shared(); }
  void unlock_shared() { inner_.unlock_shared(); }

 private:
  std::shared_mutex inner_;
};

// ---------------------------------------------------------------------------
// condition
// ---------------------------------------------------------------------------
// 「この述語が成り立つまで待つ」を表す。
//
// 述語は「引数一つを受けて bool を返す物」で、引数は別に持つ。
// mozc の書き方（base/thread.h）：
//     absl::Condition(+[](std::optional<R>* v) { return v->has_value(); }, &state_->value)
//
// 述語を関数ポインタで持つのは、condition を小さく保ち、確保しない為。
// ラムダ（引数を捕まえない物）は関数ポインタに落ちるので、この形で受かる。
class condition {
 public:
  using predicate_type = bool (*)(const void*);

  // 常に成り立つ条件。
  condition() = default;

  // 述語と、その引数。
  template <typename Arg>
  condition(bool (*predicate)(Arg), Arg arg)  // NOLINT: 意図した暗黙変換
      : predicate_(reinterpret_cast<predicate_type>(predicate)),
        argument_(const_cast<void*>(static_cast<const void*>(arg))) {}

  bool is_true() const {
    if (predicate_ == nullptr) return true;
    return predicate_(argument_);
  }

 private:
  predicate_type predicate_ = nullptr;
  void* argument_ = nullptr;
};

// 何も待たない条件。
inline condition true_condition() { return condition(); }

// ---------------------------------------------------------------------------
// mutex_lock
// ---------------------------------------------------------------------------
// 鍵を掛けたまま、条件が成り立つまで待つ。
//
// 使い方（mozc の形）：
//     absl::MutexLock lock(&state_->mutex, absl::Condition(&pred, &value));
//     // ここへ来た時、pred は成り立っている
//
// 範囲を抜けると鍵を外す。
class mutex_lock {
 public:
  explicit mutex_lock(mutex* m) : mutex_(m) { mutex_->lock(); }
  // mozc は参照で渡す（mutex_lock guard(mutex_);）。Adseil は参照を受けるので、こちらも受ける。
  explicit mutex_lock(mutex& m) : mutex_(&m) { mutex_->lock(); }

  // 条件が成り立つまで待つ。
  mutex_lock(mutex* m, condition cond) : mutex_(m) {
    std::unique_lock<std::mutex> lock(mutex_->native_handle());
    // 条件が成り立つまで待つ。Abseil のように「述語が成り立つまで」を回す。
    // 条件変数は要らない（待つ相手が「他の thread が値を入れる」なので、
    // 値を入れた側が notify しない為。ここでは素直に回す）。
    //
    // 注意：これは「回りながら待つ」なので、CPU を使う。mozc の使い方
    // （すぐ成り立つか、別の thread がすぐ入れる）には足りるが、
    // 長く待つ所には向かない。README に書いた。
    while (!cond.is_true()) {
      lock.unlock();
      std::this_thread::yield();
      lock.lock();
    }
    lock.release();  // mutex_lock が後で unlock する
  }

  ~mutex_lock() {
    if (mutex_ != nullptr) mutex_->unlock();
  }

  mutex_lock(const mutex_lock&) = delete;
  mutex_lock& operator=(const mutex_lock&) = delete;

  mutex_lock(mutex_lock&& other) noexcept : mutex_(other.mutex_) {
    other.mutex_ = nullptr;
  }

 private:
  mutex* mutex_ = nullptr;
};

// 鍵を読む側で掛ける。
//
// 二つの鍵を受ける理由：mozc は absl::ReaderMutexLock / absl::WriterMutexLock を
// **plain な absl::Mutex に**掛けている（engine/data_loader.cc など）。Abseil の Mutex は
// 読む側と書く側の両方の掛け方を一つの型で持つが、nbase の mutex は std::mutex なので
// 共有の掛け方が無い。だから plain な mutex を受けた時は、読む側も排他の掛け方にする。
// 「要るより強い」側へ倒れるだけで、正しさは変わらない（遅くはなる）。
class reader_mutex_lock {
 public:
  explicit reader_mutex_lock(shared_mutex* m) : shared_(m) { shared_->lock_shared(); }
  explicit reader_mutex_lock(mutex* m) : plain_(m) { plain_->lock(); }
  explicit reader_mutex_lock(mutex& m) : plain_(&m) { plain_->lock(); }
  ~reader_mutex_lock() {
    if (shared_ != nullptr) shared_->unlock_shared();
    if (plain_ != nullptr) plain_->unlock();
  }
  reader_mutex_lock(const reader_mutex_lock&) = delete;
  reader_mutex_lock& operator=(const reader_mutex_lock&) = delete;

 private:
  shared_mutex* shared_ = nullptr;
  mutex* plain_ = nullptr;
};

// 鍵を書く側で掛ける。
// 書く側。plain な mutex と共有の mutex の両方を受ける（読む側と同じ理由）。
class writer_mutex_lock {
 public:
  explicit writer_mutex_lock(shared_mutex* m) : mutex_(m) { mutex_->lock(); }
  explicit writer_mutex_lock(mutex* m) : plain_(m) { plain_->lock(); }
  explicit writer_mutex_lock(mutex& m) : plain_(&m) { plain_->lock(); }
  ~writer_mutex_lock() {
    if (mutex_ != nullptr) mutex_->unlock();
    if (plain_ != nullptr) plain_->unlock();
  }
  writer_mutex_lock(const writer_mutex_lock&) = delete;
  writer_mutex_lock& operator=(const writer_mutex_lock&) = delete;

 private:
  shared_mutex* mutex_ = nullptr;
  mutex* plain_ = nullptr;
};

// ---------------------------------------------------------------------------
// notification
// ---------------------------------------------------------------------------
// 一度だけ知らせる。待つ側は全員起きる。
//
// 使い方：
//   notification done;
//   // 別の thread: done.notify();
//   // 待つ側: done.wait_for_notification();
//
// 一度知らせたら、後から待つ側もすぐ返る（Abseil と同じ）。
class notification {
 public:
  notification() = default;
  notification(const notification&) = delete;
  notification& operator=(const notification&) = delete;

  void notify() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      notified_ = true;
    }
    cv_.notify_all();
  }

  // 知らされるまで待つ。
  void wait_for_notification() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return notified_; });
  }

  // 知らされていれば true を返し、そうでなければ知らされるまで待って true を返す。
  bool wait_for_notification_with_timeout(int64_t milliseconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, std::chrono::milliseconds(milliseconds),
                        [this] { return notified_; });
  }

  bool has_been_notified() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return notified_;
  }

  // 上の別名の口。

  // mozc の source は Abseil の綴り（Notify / WaitForNotification / HasBeenNotified /
  // WaitForNotificationWithTimeout）で書かれている。nbase の名前だけにすると、全 call site を
  // 書き換える事になる。同じクラスの別名の口として置く（別の型・別の実装ではない）。
  void Notify() { notify(); }
  void WaitForNotification() { wait_for_notification(); }
  bool HasBeenNotified() const { return has_been_notified(); }
  // 時間の型（nbase::duration）は time.h にあり、sync.h はそれを読まない（互いに独立させる）。
  // だから待つ時間は、どんな「時」の型でも受けてミリ秒に直す。nbase::duration も
  // std::chrono::duration も、count()/ミリ秒の意味が同じなのでここで受かる。
  // 時間の型は二つある：nbase::duration（mozc の核）と std::chrono の物。
  // sync.h は time.h を読まないので、どちらも「to_int64_milliseconds を持つ型」として受ける。
  template <typename D>
  bool WaitForNotificationWithTimeout(D timeout) {
    if constexpr (std::is_arithmetic_v<D>) {
      return wait_for_notification_with_timeout(static_cast<int64_t>(timeout));
    } else {
      return wait_for_notification_with_timeout(timeout.to_int64_milliseconds());
    }
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  bool notified_ = false;
};

// ---------------------------------------------------------------------------
// once_flag / call_once
// ---------------------------------------------------------------------------
// 一度だけ走らせる。
//
// std::once_flag / std::call_once と同じ物。名前を nbase の物にしてある。
using once_flag = std::once_flag;

template <typename F, typename... Args>
inline void call_once(once_flag& flag, F&& f, Args&&... args) {
  std::call_once(flag, std::forward<F>(f), std::forward<Args>(args)...);
}


// thread の番号。Abseil は base_internal::GetCachedTID で、thread_local に一度だけ問い合わせる。
// nbase も同じ考えで、この thread の番号を一度だけ取っておく。Nocturne では thread の番号は
// 核が持つ物で、C ライブラリーの口から取る（n_thread_id）。ホストで組む時は std の物を使う。
namespace base_internal {
inline uint64_t GetCachedTID() {
  static thread_local const uint64_t id = [] {
    return static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
  }();
  return id;
}
// 回りながら待つ鍵。Abseil の base_internal::SpinLock に当たる。
//
// mozc は base/container/flat_concurrent_cache.h で、bucket ごとの小さな鍵に使う
// （掛かっている時間が非常に短い所）。std::mutex でも正しくは動くが、確保した
// 配列の中に鍵を何万も置くので、大きさが小さい事に意味がある。
//
// std::atomic_flag の test_and_set を回すだけ。待つ側は yield する。
// 注意：これは「短い間だけ掛かる」前提の鍵で、長く持つと CPU を無駄に使う。
class SpinLock {
 public:
  SpinLock() = default;
  SpinLock(const SpinLock&) = delete;
  SpinLock& operator=(const SpinLock&) = delete;

  void lock() {
    while (flag_.test_and_set(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
  }
  void unlock() { flag_.clear(std::memory_order_release); }
  bool try_lock() { return !flag_.test_and_set(std::memory_order_acquire); }

 private:
  std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
};

// 鍵を持っている間だけ掛ける包み。Abseil の SpinLockHolder に当たる。
class SpinLockHolder {
 public:
  explicit SpinLockHolder(SpinLock* lock) : lock_(lock) { lock_->lock(); }
  ~SpinLockHolder() {
    if (lock_ != nullptr) lock_->unlock();
  }
  SpinLockHolder(const SpinLockHolder&) = delete;
  SpinLockHolder& operator=(const SpinLockHolder&) = delete;

 private:
  SpinLock* lock_ = nullptr;
};

}  // namespace base_internal

}  // namespace nbase