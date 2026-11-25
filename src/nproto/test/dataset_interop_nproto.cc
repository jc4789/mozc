// nproto 側。本物の protobuf と同じ翻訳単位に置けないので、別の program にする。
#include <cstdio>
#include <string>
#include "data_manager/dataset.nproto.h"

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const std::string mode = argv[1];
  const std::string path = argv[2];
  if (mode == "write") {
    ::mozc::DataSetMetadata md;
    md.add_entries()->set_name("a");
    md.mutable_entries(0)->set_offset(10);
    md.mutable_entries(0)->set_size(20);
    md.add_entries()->set_name("b");
    md.mutable_entries(1)->set_offset(30);
    std::string bytes;
    if (!md.SerializeToString(&bytes)) return 1;
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    std::printf("nproto wrote %zu bytes\n", bytes.size());
    return 0;
  }
  if (mode == "read") {
    std::string bytes;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 1;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes.append(buf, n);
    std::fclose(f);
    ::mozc::DataSetMetadata md;
    if (!md.ParseFromString(bytes)) { std::printf("nproto parse FAILED\n"); return 1; }
    if (md.entries_size() != 2 || md.entries(0).name() != "a" ||
        md.entries(0).offset() != 10 || md.entries(1).offset() != 30) {
      std::printf("nproto content FAILED\n");
      return 1;
    }
    std::printf("nproto parsed real protobuf bytes (%zu bytes)\n", bytes.size());
    std::printf("%s", md.DebugString().c_str());
    return 0;
  }
  return 2;
}
