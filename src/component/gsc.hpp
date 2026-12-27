#pragma once

#include "../engine.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gsc {
struct discovered_script {
  std::string asset_name;
  std::string load_name;
  std::filesystem::path file_path;
  bool is_override;
  bool valid_source;
};

std::filesystem::path scripts_root();
std::vector<discovered_script> discover_scripts();

// Wraps plaintext GSC/CSC source into BO1's FastFile RawFile format:
//   [uint32 uncompressed_len][uint32 compressed_len][RFC-1950 stored-block zlib stream]
std::vector<uint8_t> pack_rawfile_zlib(std::string_view source);
bool unpack_rawfile_zlib(const uint8_t *data, size_t len, std::string &out);

// Resolves a custom plaintext .gsc/.csc RawFile override from scripts_root().
engine::raw_file *resolve_rawfile(std::string_view name);
void clear_cache();
} // namespace gsc
