// 本物の protobuf 側。
#include <cstdio>
#include <string>
#include "data_manager/dataset.pb.h"

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const std::string mode = argv[1];
  const std::string path = argv[2];
  std::string bytes;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return 1;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes.append(buf, n);
  std::fclose(f);
  ::mozc::DataSetMetadata md;
  if (!md.ParseFromString(bytes)) { std::printf("real protobuf parse FAILED\n"); return 1; }
  if (md.entries_size() != 2 || md.entries(0).name() != "a" ||
      md.entries(0).offset() != 10 || md.entries(1).offset() != 30) {
    std::printf("real protobuf content FAILED\n");
    return 1;
  }
  std::printf("real protobuf parsed nproto bytes (%zu bytes)\n", bytes.size());
  std::printf("%s", md.Utf8DebugString().c_str());
  // 読み直したものを書き戻して、byte 列が同じか見る。
  std::string again = md.SerializeAsString();
  f = std::fopen((path + ".real").c_str(), "wb");
  std::fwrite(again.data(), 1, again.size(), f);
  std::fclose(f);
  return again == bytes ? 0 : 1;
}
