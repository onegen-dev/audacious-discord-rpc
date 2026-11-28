/**
 * @file covers.hpp
 * @brief Cover art fetching functionality for Audacious Discord RPC.
 * @author onegen <onegen@onegen.dev>
 * @date 2026-09-18 (last modified)
 *
 * @license MIT
 * @copyright Copyright (c) 2025–2026 onegen
 *
 */

#pragma once

#include <glaze/glaze.hpp>

#include <algorithm>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "cover-cache.hpp"
#include "fetch.hpp"
#include "isrc.hpp"

constexpr unsigned int FETCH_DEBOUNCE = 2000;  // [ms]
constexpr unsigned int FETCH_MAX_RETRIES = 5;

/* === Cache === */

static CoverArtCache cache(
    /* max_items */ 256,
    /* max_bytes (1 MiB) */ (1 << 20),
    /* TTL (1 hr) */ std::chrono::seconds(3600));

/* === Helpers === */

inline std::string esc_quotes(const std::string& s) {
     std::string r;
     r.reserve(s.size());
     for (char c : s)
          if (c == '"' || c == '\\')
               r += '\\', r += c;
          else
               r += c;
     return r;
}

inline bool stop_sleep(unsigned int ms, const std::stop_token& stop) {
     constexpr unsigned int SLICE = 100;  // [ms]
     for (unsigned int slept = 0; slept < ms; slept += SLICE) {
          if (stop.stop_requested()) return false;
          std::this_thread::sleep_for(
              std::chrono::milliseconds(std::min(SLICE, ms - slept)));
     }
     return !stop.stop_requested();
}

/* === Structs for fetched objects === */

/**
 * MusicBrainz media object
 * @date 2026-11-28
 */
struct MBMedia {
     std::string format;
};

/**
 * MusicBrainz artist credit object
 * @date 2026-11-28
 */
struct MBArtistCredit {
     std::string name;
};

/**
 * MusicBrainz release object
 * @see https://musicbrainz.org/doc/MusicBrainz_API/Search#Release
 * @note Many fields in the schema irrelevant to this project are omitted.
 *       Please refer to the full schema in the above link for more details
 *       and potential capabilities and future additions.
 * @date 2026-06-03
 */
struct MBRelease {
     std::string id;            // MBID (UUID-like)
     unsigned short int score;  // Relevance score (0-100)
     std::string title;
     std::string status;
     std::string packaging;
     std::string date;
     std::string country;  // ISO 3166-1 alpha-2 code
     std::string barcode;
     std::vector<MBMedia> media;
     std::vector<MBArtistCredit> artist_credit;
     unsigned int track_count = 1;
     unsigned int disc_count = 1;
};

/**
 * MusicBrainz recording object
 * @see https://musicbrainz.org/doc/MusicBrainz_API/Search#Recording
 * @date 2026-11-28
 */
struct MBRecording {
     std::string id;            // MBID (UUID-like)
     unsigned short int score;  // Relevance score (0-100)
     std::vector<MBRelease> releases;
};

/** MusicBrainz release search result */
struct MBReleaseSearchResult {
     unsigned int count;
     unsigned int offset;
     std::vector<MBRelease> releases;
};

/** MusicBrainz recording search result */
struct MBRecordingSearchResult {
     unsigned int count;
     unsigned int offset;
     std::vector<MBRecording> recordings;
};

template <> struct glz::meta<MBRelease> {
     static constexpr std::string_view rename_key(const std::string_view key) {
          if (key == "text_representation") return "text-representation";
          if (key == "artist_credit") return "artist-credit";
          if (key == "release_group") return "release-group";
          if (key == "track_count") return "track-count";
          if (key == "disc_count") return "disc-count";
          if (key == "label_info") return "label-info";
          return key;
     }
};

/**
 * Cover Art Archive image object
 * @see https://musicbrainz.org/doc/Cover_Art_Archive/API
 */
struct CAAImage {
     std::string image;  // Full-size image URL
     std::map<std::string, std::string> thumbnails;
     std::vector<std::string> types;
     bool front = false;
     bool back = false;
     bool approved = false;
};

struct CAAImageSearchResult {
     std::string release;
     std::vector<CAAImage> images;
};

/* === Functions for extracting MBID with various methods === */

inline std::optional<std::string> get_mbid_by_artist_and_album(
    const std::string& artist, const std::string& album,
    std::stop_token stop = {}, unsigned long long this_req_id = 0) {
     /* The query disregards the track artist, focusing on the album artist
      * a la LastFM. Album title is prioritised over album alias. Artist
      * name is also checked for label (for compilations, like Monstercat,
      * which MB often tags as "Various Artists") but most users use
      * "Monstercat". Artist match is slightly prioritised over label. All
      * formats are accepted (for e.g. CD rips) but digital media has
      * slight priority. Only matches with score >= 90 are considered
      * + only front cover is used. If no match or error occurs, function
      * returns nullopt (Audacious logo shown instead).
      */

     auto esc_album = esc_quotes(album);
     auto esc_artist = esc_quotes(artist);
     std::string q = "(\"" + esc_album + "\"^2 OR alias:\"" + esc_album
                     + "\")^3 AND (artistname:\"" + esc_artist
                     + "\"^2 OR artist:\"" + esc_artist + "\"^2 OR label:\""
                     + esc_artist
                     + "\") AND (format:\"Digital Media\"^2 OR format:*)"
                     + " AND NOT status:\"Pseudo-Release\"";
     std::string req = "https://musicbrainz.org/ws/2/release?query="
                       + static_cast<std::string>(str_encode_percent(q.c_str()))
                       + "&fmt=json";

     // MB (get release MBID)
     if (stop.stop_requested()) return std::nullopt;
     FetchRes mb_res
         = fetch(req, {{"Accept", "application/json"}}, "GET", "", stop);
     if (mb_res.status_exe != 0) {
          AUDINFO(
              "Discord RPC: MusicBrainz fetch failed, exe code %u (task "
              "%llu)\r\n",
              mb_res.status_exe, this_req_id);
          return std::nullopt;
     } else if (mb_res.status_http == 503) {
          // Classic MB response, MB editors know this message intimately
          AUDINFO(
              "Discord RPC: MusicBrainz web server is currently busy "
              "(task %llu)\r\n",
              this_req_id);
          return std::nullopt;
     } else if (mb_res.status_http != 200) {
          AUDINFO(
              "Discord RPC: MusicBrainz fetch failed, HTTP code %u (task "
              "%llu)\r\n",
              mb_res.status_http, this_req_id);
          return std::nullopt;
     }

     MBReleaseSearchResult mb_search{};
     glz::error_ctx error
         = glz::read<glz::opts{.error_on_unknown_keys = false}>(mb_search,
                                                                mb_res.data);
     if (error) {
          AUDINFO("Discord RPC: MusicBrainz sent a bad JSON (task %llu)\r\n",
                  this_req_id);
          return std::nullopt;
     } else if (mb_search.count == 0 || mb_search.releases.empty()) {
          AUDINFO("Discord RPC: MusicBrainz found no releases (task %llu)\r\n",
                  this_req_id);
          return std::nullopt;
     }

     MBRelease& mb_release = mb_search.releases[0];
     if (mb_release.score < 90) {
          AUDINFO(
              "Discord RPC: MusicBrainz found no good-enough releases "
              "(task %llu)\r\n",
              this_req_id);
          return std::nullopt;
     }

     std::string mbid = mb_release.id;
     AUDDBG("Discord RPC: MusicBrainz found release %s (task %llu)\r\n",
            mbid.c_str(), this_req_id);

     return mbid;
}

inline std::optional<std::string> get_mbid_by_isrc(
    const std::string& isrc, bool& is_not_found, std::stop_token stop = {},
    unsigned long long this_req_id = 0) {
     // Should be fine i guess, ISRC is alphanumeric and doesnt require escaping
     std::string req
         = std::string("https://musicbrainz.org/ws/2/recording?query=")
           + "isrc:" + isrc + "&fmt=json";

     // MB (get release MBID)
     if (stop.stop_requested()) return std::nullopt;
     FetchRes mb_res
         = fetch(req, {{"Accept", "application/json"}}, "GET", "", stop);
     if (mb_res.status_exe != 0) {
          AUDINFO(
              "Discord RPC: MusicBrainz fetch failed, exe code %u (task "
              "%llu)\r\n",
              mb_res.status_exe, this_req_id);
          return std::nullopt;
     } else if (mb_res.status_http == 503) {
          // Classic MB response, MB editors know this message intimately
          AUDINFO(
              "Discord RPC: MusicBrainz web server is currently busy "
              "(task %llu)\r\n",
              this_req_id);
          return std::nullopt;
     } else if (mb_res.status_http != 200) {
          AUDINFO(
              "Discord RPC: MusicBrainz fetch failed, HTTP code %u (task "
              "%llu)\r\n",
              mb_res.status_http, this_req_id);
          return std::nullopt;
     }

     MBRecordingSearchResult mb_search{};
     glz::error_ctx error
         = glz::read<glz::opts{.error_on_unknown_keys = false}>(mb_search,
                                                                mb_res.data);
     if (error) {
          AUDINFO("Discord RPC: MusicBrainz sent a bad JSON (task %llu)\r\n",
                  this_req_id);
          return std::nullopt;
     } else if (mb_search.count == 0 || mb_search.recordings.empty()) {
          AUDINFO(
              "Discord RPC: MusicBrainz found no recordings (task %llu)\r\n",
              this_req_id);
          is_not_found = true;
          return std::nullopt;
     }

     MBRecording& mb_recording = mb_search.recordings[0];
     if (mb_recording.score < 90) {
          AUDINFO(
              "Discord RPC: MusicBrainz found no good-enough recordings "
              "(task %llu)\r\n",
              this_req_id);
          return std::nullopt;
     }

     if (mb_recording.releases.empty()) {
          AUDINFO(
              "Discord RPC: MusicBrainz found no releases inside recording "
              "(task %llu)\r\n",
              this_req_id);
          return std::nullopt;
     }

     // It is preferrable to use Digital Media release, other types of releases
     // might have missing cover art
     for (const MBRelease& release : mb_recording.releases) {
          if (!release.artist_credit.empty()
              && release.artist_credit[0].name == "Various Artists") {
               continue;
          }
          for (const MBMedia& media : release.media) {
               if (media.format == "Digital Media") {
                    AUDDBG(
                        "Discord RPC: MusicBrainz found digital media release "
                        "%s (task "
                        "%llu)\r\n",
                        release.id.c_str(), this_req_id);
                    return release.id;
               }
          }
     }

     // Best effort? Might return something unrelated
     std::string mbid = mb_recording.releases[0].id;
     AUDDBG("Discord RPC: MusicBrainz found release %s (task %llu)\r\n",
            mbid.c_str(), this_req_id);

     return mbid;
}

/* === Exported Function === */

// TODO: Function this big probably should not be in a header file.
inline std::optional<std::string> cover_lookup(const std::string& artist,
                                               const std::string& album,
                                               const std::string& file_path,
                                               std::stop_token stop = {},
                                               unsigned long long this_req_id
                                               = 0) {
     // Cache
     auto cache_res = cache.get(artist, album);
     if (cache_res.has_value()) {
          AUDDBG("Discord RPC: Cover cache hit!\r\n");
          return cache_res;
     } else {
          AUDDBG("Discord RPC: Cover cache miss, fetching...\r\n");
     }

     std::string isrc;
     bool isrc_not_found = false;
     if (file_path.ends_with(".flac")) {
          std::ifstream file(file_path, std::ios::binary);
          isrc = extract_isrc_flac(file);
     }

     if (isrc.empty()) {
          AUDDBG("Discord RPC: ISRC is not available in audio metadata\r\n");
     }

     unsigned int tries = 0;
     do {
          // 2 second debounce (in case user is mashing NEXT)
          if (!stop_sleep(FETCH_DEBOUNCE, stop)) return std::nullopt;

          std::optional<std::string> mbid_opt;
          if (!isrc.empty() && !isrc_not_found) {
               mbid_opt
                   = get_mbid_by_isrc(isrc, isrc_not_found, stop, this_req_id);
          } else {
               mbid_opt = get_mbid_by_artist_and_album(artist, album, stop,
                                                       this_req_id);
          }
          if (!mbid_opt) {
               continue;
          }
          std::string mbid = mbid_opt.value();

          // CAA (fetch all artwork)
          if (stop.stop_requested()) return std::nullopt;
          FetchRes caa_res
              = fetch("https://coverartarchive.org/release/" + mbid,
                      {{"Accept", "application/json"}}, "GET", "", stop);
          if (caa_res.status_exe != 0) {
               AUDINFO(
                   "Discord RPC: CAA fetch failed, exe code %u (task %llu)\r\n",
                   caa_res.status_exe, this_req_id);
               continue;
          } else if (caa_res.status_http == 400) {
               AUDINFO(
                   "Discord RPC: CAA fetch reported bad request (task "
                   "%llu)\r\n",
                   this_req_id);
               continue;
          } else if (caa_res.status_http == 404) {
               AUDINFO("Discord RPC: CAA found no cover art (task %llu)\r\n",
                       this_req_id);
               continue;
          } else if (caa_res.status_http != 200) {
               AUDINFO(
                   "Discord RPC: CAA fetch failed, HTTP code %u (task "
                   "%llu)\r\n",
                   caa_res.status_http, this_req_id);
               continue;
          }

          // CAA (parse and find front cover)
          CAAImageSearchResult caa_search{};
          glz::error_ctx error
              = glz::read<glz::opts{.error_on_unknown_keys = false}>(
                  caa_search, caa_res.data);
          if (error) {
               AUDINFO("Discord RPC: CAA sent a bad JSON (task %llu)\r\n",
                       this_req_id);
               continue;
          } else if (caa_search.images.empty()) {
               AUDINFO("Discord RPC: CAA found no images (task %llu)\r\n",
                       this_req_id);
               return std::nullopt;
          }

          for (const CAAImage& image : caa_search.images) {
               if (!image.front) continue;
               std::string image_url;
               if (image.thumbnails.contains("1200")) {
                    image_url = image.thumbnails.at("1200");
                    AUDINFO(
                        "Discord RPC: CAA found a large front image (task "
                        "%llu)\r\n",
                        this_req_id);
               } else if (image.thumbnails.contains("large")) {
                    image_url = image.thumbnails.at("large");
                    AUDINFO(
                        "Discord RPC: CAA found a medium front image (task "
                        "%llu)\r\n",
                        this_req_id);
               } else if (image.thumbnails.contains("small")) {
                    image_url = image.thumbnails.at("small");
                    AUDINFO(
                        "Discord RPC: CAA found a small front image (task "
                        "%llu)\r\n",
                        this_req_id);
               } else {
                    image_url = image.image;
                    AUDINFO(
                        "Discord RPC: CAA found a direct-only front image "
                        "(task %llu)\r\n",
                        this_req_id);
               }

               if (image_url.empty()) continue;
               cache.put(artist, album, image_url);
               return image_url;
          }

          AUDINFO("Discord RPC: CAA found no front images (task %llu)\r\n",
                  this_req_id);
          return std::nullopt;
     } while (++tries < FETCH_MAX_RETRIES);

     AUDINFO("Discord RPC: Cover fetch failed after %u retries (task %llu)\r\n",
             FETCH_MAX_RETRIES, this_req_id);
     return std::nullopt;
}