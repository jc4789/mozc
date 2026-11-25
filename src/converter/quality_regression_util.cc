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

#include "converter/quality_regression_util.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <sstream>  // NOLINT
#include <string>
#include <utility>
#include <vector>

#include "nbase/container.h"
#include "nbase/log.h"
#include "nbase/status.h"
#include "nbase/status.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/string.h"
#include "nbase/span.h"
#include "base/file_stream.h"
#include "base/number_util.h"
#include "base/text_normalizer.h"
#include "base/util.h"
#include "composer/composer.h"
#include "composer/table.h"
#include "converter/candidate.h"
#include "converter/converter_interface.h"
#include "converter/segments.h"
#include "protocol/commands.nproto.h"
#include "request/conversion_request.h"
#include "re2/re2.h"

namespace mozc {
namespace quality_regression {
namespace {

using converter::Candidate;

constexpr nbase::string_view kConversionExpect = "Conversion Expected";
constexpr nbase::string_view kConversionNotExpect = "Conversion Not Expected";
constexpr nbase::string_view kConversionMatch = "Conversion Match";
constexpr nbase::string_view kConversionNotMatch = "Conversion Not Match";
constexpr nbase::string_view kReverseConversionExpect =
    "ReverseConversion Expected";
constexpr nbase::string_view kReverseConversionNotExpect =
    "ReverseConversion Not Expected";
// For now, suggestion and prediction are using same implementation
constexpr nbase::string_view kPredictionExpect = "Prediction Expected";
constexpr nbase::string_view kPredictionNotExpect = "Prediction Not Expected";
constexpr nbase::string_view kSuggestionExpect = "Suggestion Expected";
constexpr nbase::string_view kSuggestionNotExpect = "Suggestion Not Expected";
// Zero query
constexpr nbase::string_view kZeroQueryExpect = "ZeroQuery Expected";
constexpr nbase::string_view kZeroQueryNotExpect = "ZeroQuery Not Expected";

int32_t GetRank(nbase::string_view value, const Segments& segments,
                size_t current_segment) {
  if (current_segment >= segments.segments_size()) {
    return value.empty() ? 0 : -1;
  }
  const Segment& seg = segments.segment(current_segment);
  int rank = 0;
  nbase::flat_hash_set<nbase::string_view> dedup;
  for (const Candidate* cand : seg.candidates()) {
    nbase::string_view cand_value = cand->value;
    const bool new_value = dedup.insert(cand_value).second;
    if (!new_value) {
      // The value is duplicated and already checked.
      // The duplicated values are trimmed after the conversion process anyway.
      continue;
    }

    if (!value.starts_with(cand_value)) {
      rank++;
      continue;
    }
    const size_t next_segment =
        current_segment + cand->effective_converted_segment_count();
    const int rest =
        GetRank(value.substr(cand_value.size()), segments, next_segment);
    if (rest == -1) {
      rank++;
      continue;
    }
    return rank + rest;
  }
  return -1;
}

nbase::status_or<uint32_t> GetPlatformFromString(nbase::string_view str) {
  std::string lower;
  lower.assign(str.data(), str.size());
  Util::LowerString(&lower);
  if (lower == "desktop") {
    return QualityRegressionUtil::DESKTOP;
  }
  if (lower == "oss") {
    return QualityRegressionUtil::OSS;
  }
  if (lower == "mobile") {
    return QualityRegressionUtil::MOBILE;
  }
  if (lower == "preload") {
    return QualityRegressionUtil::PRELOAD;
  }
  if (lower == "all") {
    return QualityRegressionUtil::ALL;
  }
  return nbase::invalid_argument_error(
      nbase::str_cat("Unknown platform name: ", str));
}
}  // namespace

std::string QualityRegressionUtil::TestItem::OutputAsTSV() const {
  std::ostringstream os;
  os << label << '\t' << key << '\t' << expected_value << '\t' << command
     << '\t' << expected_rank << '\t' << accuracy << '\t' << platform;
  // TODO(toshiyuki): platform enum to string
  return os.str();
}

nbase::status QualityRegressionUtil::TestItem::ParseFromTSV(
    nbase::string_view line) {
  std::vector<nbase::string_view> tokens =
      nbase::str_split(line, '\t', nbase::skip_empty());
  if (tokens.size() < 4) {
    return nbase::invalid_argument_error(
        nbase::str_cat("Invalid token size: ", line));
  }
  label.assign(tokens[0].data(), tokens[0].size());
  key.assign(tokens[1].data(), tokens[1].size());
  expected_value = TextNormalizer::NormalizeText(tokens[2]);
  command.assign(tokens[3].data(), tokens[3].size());

  if (tokens.size() == 4) {
    if (command.starts_with(kConversionExpect) &&
        command != kConversionExpect) {
      constexpr int kSize = std::size(kConversionExpect);  // Size with '\0'.
      expected_rank = NumberUtil::SimpleAtoi(command.substr(kSize));
      command = kConversionExpect;
    } else {
      expected_rank = 0;
    }
  } else {
    expected_rank = NumberUtil::SimpleAtoi(tokens[4]);
  }

  if (tokens.size() > 5) {
    NumberUtil::SafeStrToDouble(tokens[5], &accuracy);
  } else {
    accuracy = 1.0;
  }
  platform = 0;
  if (tokens.size() >= 7) {
    std::vector<nbase::string_view> platforms =
        nbase::str_split(tokens[6], ',', nbase::skip_empty());
    for (size_t i = 0; i < platforms.size(); ++i) {
      auto result = GetPlatformFromString(platforms[i]);
      if (!result.ok()) {
        return std::move(result.status());
      }
      platform |= *result;
    }
  } else {
    // Default platform: desktop
    platform = QualityRegressionUtil::DESKTOP;
  }
  return nbase::ok_status();
}

QualityRegressionUtil::QualityRegressionUtil(
    std::shared_ptr<const ConverterInterface> converter)
    : converter_(converter) {}

namespace {
nbase::status ParseFileInternal(
    nbase::string_view filename,
    std::vector<QualityRegressionUtil::TestItem>* outputs) {
  // TODO(taku): support an XML file of Mozcsu.
  InputFileStream ifs(filename);
  if (!ifs.good()) {
    return nbase::unavailable_error(nbase::str_cat("Failed to read: ", filename));
  }
  std::string line;
  while (!std::getline(ifs, line).fail()) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    QualityRegressionUtil::TestItem item;
    if (!item.ParseFromTSV(line).ok()) {
      return nbase::invalid_argument_error(
          nbase::str_cat("Failed to parse: ", line));
    }
    outputs->push_back(item);
  }
  return nbase::ok_status();
}
}  // namespace

// static
nbase::status QualityRegressionUtil::ParseFile(nbase::string_view filename,
                                              std::vector<TestItem>* outputs) {
  outputs->clear();
  return ParseFileInternal(filename, outputs);
}

// static
nbase::status QualityRegressionUtil::ParseFiles(
    nbase::span<const std::string> filenames, std::vector<TestItem>* outputs) {
  outputs->clear();
  for (nbase::string_view filename : filenames) {
    const nbase::status result = ParseFileInternal(filename, outputs);
    if (!result.ok()) {
      return result;
    }
  }
  return nbase::ok_status();
}

nbase::status_or<bool> QualityRegressionUtil::ConvertAndTest(
    const TestItem& item, std::string* actual_value) {
  nbase::string_view key = item.key;
  nbase::string_view expected_value = item.expected_value;
  nbase::string_view command = item.command;
  const int expected_rank = item.expected_rank;

  CHECK(actual_value);
  Segments segments;
  converter_->ResetConversion(&segments);
  actual_value->clear();

  auto table = std::make_shared<composer::Table>();
  config_.set_use_typing_correction(true);

  if (command == kConversionExpect || command == kConversionNotExpect ||
      command == kConversionMatch || command == kConversionNotMatch) {
    composer::Composer composer(table, request_, config_);
    composer.SetPreeditTextForTestOnly(key);
    const ConversionRequest conv_req = ConversionRequestBuilder()
                                           .SetComposer(composer)
                                           .SetRequestView(request_)
                                           .SetConfigView(config_)
                                           .Build();
    if (!converter_->StartConversion(conv_req, &segments)) {
      return nbase::unknown_error(nbase::str_cat(
          "StartConversionForRequest failed: ", item.OutputAsTSV()));
    }
  } else if (command == kReverseConversionExpect ||
             command == kReverseConversionNotExpect) {
    if (!converter_->StartReverseConversion(&segments, key)) {
      return nbase::unknown_error("StartReverseConversion failed");
    }
  } else if (command == kPredictionExpect || command == kPredictionNotExpect) {
    composer::Composer composer(table, request_, config_);
    composer.SetPreeditTextForTestOnly(key);
    ConversionRequest::Options options;
    options.request_type = ConversionRequest::PREDICTION;
    options.use_actual_converter_for_realtime_conversion = true;
    if (request_.mixed_conversion()) {
      options.create_partial_candidates = true;
    }
    const ConversionRequest conv_req = ConversionRequestBuilder()
                                           .SetComposer(composer)
                                           .SetRequestView(request_)
                                           .SetConfigView(config_)
                                           .SetOptions(std::move(options))
                                           .Build();
    if (!converter_->StartPrediction(conv_req, &segments)) {
      return nbase::unknown_error(nbase::str_cat(
          "StartPredictionForRequest failed: ", item.OutputAsTSV()));
    }
  } else if (command == kSuggestionExpect || command == kSuggestionNotExpect) {
    composer::Composer composer(table, request_, config_);
    composer.SetPreeditTextForTestOnly(key);
    const ConversionRequest conv_req =
        ConversionRequestBuilder()
            .SetComposer(composer)
            .SetRequestView(request_)
            .SetConfigView(config_)
            .SetOptions({.request_type = ConversionRequest::SUGGESTION,
                         .use_actual_converter_for_realtime_conversion = true})
            .Build();
    if (!converter_->StartPrediction(conv_req, &segments)) {
      return nbase::unknown_error(nbase::str_cat(
          "StartPrediction for suggestion failed: ", item.OutputAsTSV()));
    }
  } else if (command == kZeroQueryExpect || command == kZeroQueryNotExpect) {
    commands::Request request = request_;
    request.set_zero_query_suggestion(true);
    request.set_mixed_conversion(true);
    {
      composer::Composer composer(table, request, config_);
      composer.SetPreeditTextForTestOnly(key);
      const ConversionRequest conv_req =
          ConversionRequestBuilder()
              .SetComposer(composer)
              .SetRequestView(request)
              .SetConfigView(config_)
              .SetOptions({.request_type = ConversionRequest::SUGGESTION,
                           .max_conversion_candidates_size = 10})
              .Build();
      if (!converter_->StartPrediction(conv_req, &segments)) {
        return nbase::unknown_error(nbase::str_cat(
            "StartSuggestion for suggestion failed: ", item.OutputAsTSV()));
      }
      if (!converter_->CommitSegmentValue(&segments, 0, 0)) {
        return nbase::unknown_error(
            nbase::str_cat("CommitSegmentValue failed: ", item.OutputAsTSV()));
      }
      converter_->FinishConversion(conv_req, &segments);
    }
    {
      // Issues zero-query request.
      composer::Composer composer(table, request, config_);
      const ConversionRequest conv_req =
          ConversionRequestBuilder()
              .SetComposer(composer)
              .SetRequestView(request)
              .SetConfigView(config_)
              .SetOptions({.request_type = ConversionRequest::PREDICTION,
                           .max_conversion_candidates_size = 10})
              .Build();
      if (!converter_->StartPrediction(conv_req, &segments)) {
        return nbase::unknown_error(nbase::str_cat(
            "StartPredictionForRequest failed: ", item.OutputAsTSV()));
      }
      segments.clear_history_segments();
    }
  } else {
    return nbase::invalid_argument_error(
        nbase::str_cat("Unknown command: ", item.OutputAsTSV()));
  }

  // No results is OK if "prediction not expect" command
  if ((command == kPredictionNotExpect || command == kSuggestionNotExpect) &&
      (segments.segments_size() == 0 ||
       (segments.segments_size() >= 1 &&
        segments.segment(0).candidates_size() == 0))) {
    return true;
  }

  for (size_t i = 0; i < segments.segments_size();) {
    const Segment& segment = segments.segment(i);
    nbase::str_append(actual_value, segment.candidate(0).value);
    i += segment.candidate(0).effective_converted_segment_count();
  }

  if (command == kConversionMatch || command == kConversionNotMatch) {
    const RE2 regex(expected_value);
    if (!regex.ok()) {
      return nbase::invalid_argument_error(
          nbase::str_cat("Invalid regex: ", expected_value));
    }
    const bool matched = RE2::FullMatch(*actual_value, regex);
    return (command == kConversionMatch) ? matched : !matched;
  }

  const int32_t actual_rank = GetRank(expected_value, segments, 0);

  bool result = (actual_rank >= 0 && actual_rank <= expected_rank);

  if (command == kConversionNotExpect ||
      command == kReverseConversionNotExpect ||
      command == kPredictionNotExpect || command == kSuggestionNotExpect ||
      command == kZeroQueryNotExpect) {
    result = !result;
  }

  return result;
}

void QualityRegressionUtil::SetRequest(const commands::Request& request) {
  request_ = request;
}

void QualityRegressionUtil::SetConfig(const config::Config& config) {
  config_ = config;
}

// static
std::string QualityRegressionUtil::GetPlatformString(
    uint32_t platform_bitfiled) {
  std::vector<std::string> v;
  if (platform_bitfiled & DESKTOP) {
    v.push_back("DESKTOP");
  }
  if (platform_bitfiled & OSS) {
    v.push_back("OSS");
  }
  if (platform_bitfiled & MOBILE) {
    v.push_back("MOBILE");
  }
  if (platform_bitfiled & PRELOAD) {
    v.push_back("PRELOAD");
  }
  if (v.empty()) {
    v.push_back("UNKNOWN");
  }
  return nbase::str_join(v, "|");
}

}  // namespace quality_regression
}  // namespace mozc
