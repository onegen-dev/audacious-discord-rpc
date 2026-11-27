/**
 * @file isrc.hpp
 * @brief ISRC parsing
 * @author Myst33d <myst33d@gmail.com>
 * @date 2026-11-28 (last modified)
 *
 * @license MIT
 * @copyright Copyright (c) 2026 Myst33d
 *
 */

#include <fstream>

inline int read_file_int(std::ifstream& file) {
     int value = 0;
     file.read(reinterpret_cast<char*>(&value), 4);
     return value;
}

inline std::string read_file_string(std::ifstream& file, int length) {
     std::string value(length + 1, '\0');
     file.read(value.data(), length);
     value.resize(length);
     return value;
}

inline std::string extract_isrc_flac(std::ifstream& file) {
     std::string magic = read_file_string(file, 4);
     if (magic != "fLaC") return "";

     int vorbis_comments_pos = -1;
     bool is_last = false;
     while (!is_last) {
          int header = read_file_int(file);
          int block_type = header & 0x7f;
          is_last = header & 0x80;
          int block_size = __builtin_bswap32(header & 0xffffff00);
          // 4 is Vorbis comments
          if (block_type == 4) {
               vorbis_comments_pos = file.tellg();
               // No use in parsing other stuff, we're here only for ISRC
               break;
          }
          file.seekg(block_size, std::ios::cur);
     }

     if (vorbis_comments_pos == -1) {
          return "";
     }

     file.seekg(vorbis_comments_pos, std::ios::beg);

     // Skip vendor string
     int vendor_string_length = read_file_int(file);
     file.seekg(vendor_string_length, std::ios::cur);

     int comment_entries_count = read_file_int(file);

     std::string isrc_comment = "";
     for (int i = 0; i < comment_entries_count; i++) {
          int comment_length = read_file_int(file);
          std::string comment_data = read_file_string(file, comment_length);
          if (comment_data.starts_with("ISRC=")
              || comment_data.starts_with("isrc=")) {
               isrc_comment = comment_data.substr(5);
          }
     }

     return isrc_comment;
}
