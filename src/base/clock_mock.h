// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#ifndef MOZC_BASE_CLOCK_MOCK_H_
#define MOZC_BASE_CLOCK_MOCK_H_

#include "nbase/string.h"
#include "nbase/time.h"
#include "base/clock.h"

namespace mozc {

// Parses the given time in RFC3399 format (see `nbase::rfc3339_full`), or
// terminates the program on failure.
nbase::time ParseTimeOrDie(nbase::string_view time);

// Standard mock clock implementation.
// This mock behaves in UTC
class ClockMock : public ClockInterface {
 public:
  explicit ClockMock(nbase::time time) : time_(time) {}

  ClockMock(const ClockMock&) = delete;
  ClockMock& operator=(const ClockMock&) = delete;

  ~ClockMock() override = default;

  nbase::time GetAbslTime() override;

  nbase::time_zone GetTimeZone() override;

  // Advances the clock.
  void Advance(nbase::duration delta) { time_ += delta; }

  // Automatically advances the clock every time it returns time.
  void AutoAdvance(nbase::duration delta) { auto_delta_ = delta; }

  void SetTime(nbase::time time) { time_ = time; }

 private:
  nbase::time time_ = nbase::infinite_past();
  nbase::time_zone timezone_ = nbase::utc_time_zone();
  // Every time user requests the time, auto_delta_ is added to time_.
  nbase::duration auto_delta_ = nbase::zero_duration();
};

// Changes the global clock with a mock during the life time of this object.
class ScopedClockMock {
 public:
  explicit ScopedClockMock(nbase::time time) : mock_(time) {
    Clock::SetClockForUnitTest(&mock_);
  }

  ScopedClockMock(const ScopedClockMock&) = delete;
  ScopedClockMock& operator=(const ScopedClockMock&) = delete;

  ~ScopedClockMock() { Clock::SetClockForUnitTest(nullptr); }

  constexpr ClockMock* operator->() { return &mock_; }
  constexpr const ClockMock* operator->() const { return &mock_; }

 private:
  ClockMock mock_;
};

}  // namespace mozc

#endif  // MOZC_BASE_CLOCK_MOCK_H_
