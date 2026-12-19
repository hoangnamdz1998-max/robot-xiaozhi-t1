#include "online_music.h"
#include "board.h"
#include "application.h"
#include "audio_codec.h"
#include "display/display.h"
#include "assets/lang_config.h"
#include "system_info.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <cJSON.h>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <vector>
#include <algorithm>

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define TAG "OnlineMusic"

static std::string UrlEncode(const std::string& str) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;
    for (char c : str) {
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else {
            escaped << '%' << std::setw(2) << ((int)(unsigned char)c);
        }
    }
    return escaped.str();
}

OnlineMusic::OnlineMusic() {}

OnlineMusic::~OnlineMusic() {
    Stop();
}

OnlineMusic& OnlineMusic::GetInstance() {
    static OnlineMusic instance;
    return instance;
}

void OnlineMusic::Stop() {
    resume_chat_on_stop_ = false;
    if (is_playing_.load()) {
        ESP_LOGI(TAG, "Stopping music playback...");
        stop_requested_ = true;
        int timeout = 30;
        while (is_playing_.load() && timeout-- > 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

void OnlineMusic::StopAndResumeChat() {
    if (is_playing_.load()) {
        ESP_LOGI(TAG, "Touch/BOOT stop music -> will resume chat mode");
        resume_chat_on_stop_ = true;
        stop_requested_ = true;
    }
}

static std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

static std::string TrimSpaces(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prev_space = true;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(c);
            prev_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

static std::string StripVietnameseAccents(const std::string& input) {
    // Decode UTF-8 codepoints and fold Vietnamese diacritics + đ/Đ to lowercase ASCII
    std::string out;
    out.reserve(input.size());
    const unsigned char* p = reinterpret_cast<const unsigned char*>(input.data());
    size_t len = input.size();
    for (size_t i = 0; i < len;) {
        uint32_t cp = 0;
        unsigned char c = p[i];
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < len) {
            cp = ((c & 0x1F) << 6) | (p[i + 1] & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < len) {
            cp = ((c & 0x0F) << 12) | ((p[i + 1] & 0x3F) << 6) | (p[i + 2] & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < len) {
            cp = ((c & 0x07) << 18) | ((p[i + 1] & 0x3F) << 12) | ((p[i + 2] & 0x3F) << 6) | (p[i + 3] & 0x3F);
            i += 4;
        } else {
            i += 1;
            continue;
        }

        if (cp >= 'A' && cp <= 'Z') {
            out.push_back((char)(cp - 'A' + 'a'));
        } else if (cp < 0x80) {
            out.push_back((char)cp);
        } else if (cp == 0x0110 || cp == 0x0111) {
            out.push_back('d');
        } else if ((cp >= 0x00C0 && cp <= 0x00C5) || (cp >= 0x00E0 && cp <= 0x00E5) ||
                   cp == 0x0102 || cp == 0x0103 || (cp >= 0x1EA0 && cp <= 0x1EB7)) {
            out.push_back('a');
        } else if ((cp >= 0x00C8 && cp <= 0x00CB) || (cp >= 0x00E8 && cp <= 0x00EB) ||
                   (cp >= 0x1EB8 && cp <= 0x1EC7)) {
            out.push_back('e');
        } else if ((cp >= 0x00CC && cp <= 0x00CF) || (cp >= 0x00EC && cp <= 0x00EF) ||
                   cp == 0x0128 || cp == 0x0129 || cp == 0x1EC8 || cp == 0x1EC9 || cp == 0x1ECA || cp == 0x1ECB) {
            out.push_back('i');
        } else if ((cp >= 0x00D2 && cp <= 0x00D6) || (cp >= 0x00F2 && cp <= 0x00F6) ||
                   cp == 0x01A0 || cp == 0x01A1 || (cp >= 0x1ECC && cp <= 0x1EE3)) {
            out.push_back('o');
        } else if ((cp >= 0x00D9 && cp <= 0x00DC) || (cp >= 0x00F9 && cp <= 0x00FC) ||
                   cp == 0x0168 || cp == 0x0169 || cp == 0x01AF || cp == 0x01B0 || (cp >= 0x1EE4 && cp <= 0x1EF1)) {
            out.push_back('u');
        } else if (cp == 0x00DD || cp == 0x00FD || cp == 0x00FF ||
                   (cp >= 0x1EF2 && cp <= 0x1EF9)) {
            out.push_back('y');
        }
    }
    return TrimSpaces(out);
}

static void NormalizeMusicQuery(std::string& song, std::string& artist) {
    // Strip hyphens (e.g. M-TP -> MTP) because '-' causes search mismatch on kd1006music
    auto strip_hyphens = [](std::string str) {
        std::string low = ToLowerAscii(str);
        size_t pos = 0;
        while ((pos = low.find("m-tp", pos)) != std::string::npos) {
            str.replace(pos, 4, "MTP");
            low.replace(pos, 4, "mtp");
            pos += 3;
        }
        for (char& c : str) {
            if (c == '-') c = ' ';
        }
        return TrimSpaces(str);
    };

    song = strip_hyphens(song);
    artist = strip_hyphens(artist);

    if (artist.empty()) {
        std::string low = ToLowerAscii(song);
        const char* markers[] = {" cua son tung", " son tung", " của sơn tùng", " sơn tùng"};
        for (const char* m : markers) {
            size_t p = low.find(m);
            if (p != std::string::npos && p > 0) {
                std::string tail = TrimSpaces(song.substr(p));
                std::string tlow = ToLowerAscii(tail);
                if (tlow.rfind("cua ", 0) == 0) {
                    tail = TrimSpaces(tail.substr(4));
                } else if (tlow.rfind("của ", 0) == 0) {
                    tail = TrimSpaces(tail.substr(6));
                }
                song = TrimSpaces(song.substr(0, p));
                artist = tail;
                break;
            }
        }
    }

    std::string alow = ToLowerAscii(artist);
    if ((alow.find("son tung") != std::string::npos ||
         alow.find("sơn tùng") != std::string::npos ||
         artist.find("SƠN TÙNG") != std::string::npos) &&
        alow.find("mtp") == std::string::npos) {
        artist += " MTP";
    }
}

namespace {

struct RandomSongEntry {
    const char* song;
    const char* artist;
};

static bool ContainsAny(const std::string& hay, const char* const* needles, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (hay.find(needles[i]) != std::string::npos) {
            return true;
        }
    }
    return false;
}

static bool IsGenericMusicQuery(const std::string& low) {
    const char* exact_generics[] = {
        "nhạc", "nhac", "mở nhạc", "mo nhac", "phát nhạc", "phat nhac",
        "nghe nhạc", "nghe nhac", "bật nhạc", "bat nhac",
        "ballad", "edm", "remix", "bolero", "lofi", "chill",
        "pop", "vpop", "v pop", "rap", "rock", "jazz", "acoustic"
    };
    for (const char* g : exact_generics) {
        if (low == g) return true;
    }

    const char* prefixes[] = {
        "nhạc ", "nhac ", "mở nhạc", "mo nhac", "phát nhạc", "phat nhac",
        "nghe nhạc", "nghe nhac", "bật nhạc", "bat nhac",
        "bài hát ", "bai hat ", "bản nhạc ", "ban nhac ",
        "tuyển tập ", "tuyen tap ", "playlist "
    };
    for (const char* p : prefixes) {
        if (low.rfind(p, 0) == 0) return true;
    }

    const char* random_markers[] = {
        "bất kỳ", "bất kì", "bat ky", "bat ki",
        "ngẫu nhiên", "ngau nhien", "gì cũng được", "gi cung duoc",
        "đổi bài", "doi bai", "bài khác", "bai khac",
        "qua bài", "qua bai", "chuyển bài", "chuyen bai",
        "bài mới", "bai moi", "tiếp theo", "tiep theo", "next"
    };
    return ContainsAny(low, random_markers, sizeof(random_markers) / sizeof(random_markers[0]));
}

static std::vector<std::string>& RecentRandomSongs() {
    static std::vector<std::string> history;
    return history;
}

static std::vector<std::string>& RecentRandomArtists() {
    static std::vector<std::string> history;
    return history;
}

static bool InHistory(const std::vector<std::string>& history, const char* value) {
    if (!value || value[0] == '\0') return false;
    for (const auto& h : history) {
        if (h == value) return true;
    }
    return false;
}

static void RecordPlayedSong(const std::string& song, const std::string& artist) {
    if (!song.empty()) {
        auto& songs = RecentRandomSongs();
        songs.erase(std::remove(songs.begin(), songs.end(), song), songs.end());
        songs.push_back(song);
        if (songs.size() > 16) {
            songs.erase(songs.begin());
        }
    }
    if (!artist.empty()) {
        auto& artists = RecentRandomArtists();
        artists.erase(std::remove(artists.begin(), artists.end(), artist), artists.end());
        artists.push_back(artist);
        if (artists.size() > 10) {
            artists.erase(artists.begin());
        }
    }
}

static void PickFromPool(const RandomSongEntry* pool, size_t count, std::string& song, std::string& artist) {
    const auto& song_hist = RecentRandomSongs();
    const auto& artist_hist = RecentRandomArtists();
    std::vector<size_t> candidates;
    candidates.reserve(count);

    // Tier 1: neither song nor artist was recently played
    for (size_t i = 0; i < count; i++) {
        if (!InHistory(song_hist, pool[i].song) && !InHistory(artist_hist, pool[i].artist)) {
            candidates.push_back(i);
        }
    }

    // Tier 2: song not recently played, avoid at least the immediate previous artist
    if (candidates.empty()) {
        for (size_t i = 0; i < count; i++) {
            bool same_last_artist = !artist_hist.empty() && pool[i].artist[0] != '\0' && artist_hist.back() == pool[i].artist;
            if (!InHistory(song_hist, pool[i].song) && !same_last_artist) {
                candidates.push_back(i);
            }
        }
    }

    // Tier 3: any song not recently played
    if (candidates.empty()) {
        for (size_t i = 0; i < count; i++) {
            if (!InHistory(song_hist, pool[i].song)) {
                candidates.push_back(i);
            }
        }
    }

    // Tier 4: avoid immediate last song
    if (candidates.empty()) {
        for (size_t i = 0; i < count; i++) {
            if (song_hist.empty() || song_hist.back() != pool[i].song || count == 1) {
                candidates.push_back(i);
            }
        }
    }

    size_t idx = candidates[(size_t)(esp_random() % candidates.size())];
    song = pool[idx].song;
    artist = pool[idx].artist;
}

static const RandomSongEntry kBalladPool[] = {
    {"Nơi này có anh", "Sơn Tùng MTP"},
    {"Tháng tư là lời nói dối của em", "Hà Anh Tuấn"},
    {"Hơn cả yêu", "Đức Phúc"},
    {"Phía sau một cô gái", "Soobin Hoàng Sơn"},
    {"Em gái mưa", "Hương Tràm"},
    {"Sau tất cả", "Erik"},
    {"Có chàng trai viết lên cây", "Phan Mạnh Quỳnh"},
    {"Ngày mai người ta lấy chồng", "Thành Đạt"},
    {"Bông hoa đẹp nhất", "Quân AP"},
    {"Ánh sao và bầu trời", "T.R.I"},
    {"Tái sinh", "Tùng Dương"},
    {"Nơi tình yêu bắt đầu", "Bùi Anh Tuấn"},
    {"Dấu mưa", "Trung Quân Idol"},
    {"Rời bỏ", "Hòa Minzy"},
    {"Hương", "Văn Mai Hương"},
    {"Giấc mơ trưa", "Thùy Chi"},
    {"Ước gì", "Mỹ Tâm"},
    {"Lạ lùng", "Vũ"},
    {"Nàng thơ", "Hoàng Dũng"},
    {"Anh khác hay em khác", "Khắc Việt"},
    {"Sống xa anh chẳng dễ dàng", "Bảo Anh"},
    {"Ai chung tình được mãi", "Đinh Tùng Huy"},
    {"Tìm lại bầu trời", "Tuấn Hưng"},
    {"Yêu một người có lẽ", "Lou Hoàng"},
};
static const RandomSongEntry kElectronicPool[] = {
    {"Lạc trôi", "Sơn Tùng MTP"},
    {"Cắt đôi nỗi sầu", "Tăng Duy Tân"},
    {"See Tình", "Hoàng Thùy Linh"},
    {"Waiting For You", "MONO"},
    {"Không thể say", "HIEUTHUHAI"},
    {"Từng quen", "Wren Evans"},
    {"Bùa yêu", "Bích Phương"},
    {"Có không giữ mất đừng tìm", "Trúc Nhân"},
    {"Trên tình bạn dưới tình yêu", "MIN"},
    {"Anh nhà ở đâu thế", "AMEE"},
    {"Có ai thương em như anh", "Tóc Tiên"},
    {"Đã lỡ yêu em nhiều", "JustaTee"},
    {"Yêu 5", "Rhymastic"},
    {"Hào quang", "RHYDER"},
    {"Thủy triều", "Quang Hùng MasterD"},
    {"Mất kết nối", "Dương Domic"},
    {"Faded", "Alan Walker"},
    {"Waiting For Love", "Avicii"},
};
static const RandomSongEntry kBoleroPool[] = {
    {"Duyên phận", "Như Quỳnh"},
    {"Sầu tím thiệp hồng", "Quang Lê"},
    {"Đắp mộ cuộc tình", "Đan Nguyên"},
    {"Giấc ngủ cô đơn", "Lệ Quyên"},
    {"Thành phố buồn", "Chế Linh"},
    {"Nhớ người yêu", "Trường Vũ"},
    {"Phận làm con gái", "Phi Nhung"},
    {"Em về kẻo trời mưa", "Cẩm Ly"},
    {"Đoạn buồn đêm mưa", "Mạnh Quỳnh"},
    {"Biển tình", "Đàm Vĩnh Hưng"},
};
static const RandomSongEntry kChillPool[] = {
    {"Nấu ăn cho em", "Đen Vâu"},
    {"Bước qua nhau", "Vũ"},
    {"Thích em hơi nhiều", "Wren Evans"},
    {"Kém duyên", "Rum"},
    {"Chìm sâu", "MCK"},
    {"Thanh xuân", "Da LAB"},
    {"Mascara", "Chillies"},
    {"Chờ đợi có đáng sợ", "Andiez"},
    {"Lần cuối", "Ngọt"},
    {"1 phút", "Andiez"},
    {"24h", "LyLy"},
    {"Chuyện đôi ta", "Emcee L"},
    {"Một triệu khả năng", "tlinh"},
    {"An thần", "Low G"},
    {"Đánh đổi", "Obito"},
    {"Có hẹn với thanh xuân", "GREY D"},
    {"Một đêm say", "Thịnh Suy"},
};
static const RandomSongEntry kKidsPool[] = {
    {"Một con vịt", ""},
    {"Cháu lên ba", ""},
    {"Bống bống bang bang", "365daband"},
    {"Con cò bé bé", "Xuân Mai"},
    {"Cả nhà thương nhau", ""},
    {"Rửa mặt như mèo", ""},
};
static const RandomSongEntry kGeneralPool[] = {
    {"Chúng ta của hiện tại", "Sơn Tùng MTP"},
    {"Nấu ăn cho em", "Đen Vâu"},
    {"Tháng tư là lời nói dối của em", "Hà Anh Tuấn"},
    {"See Tình", "Hoàng Thùy Linh"},
    {"Cắt đôi nỗi sầu", "Tăng Duy Tân"},
    {"Ước gì", "Mỹ Tâm"},
    {"Hơn cả yêu", "Đức Phúc"},
    {"Phía sau một cô gái", "Soobin Hoàng Sơn"},
    {"Em gái mưa", "Hương Tràm"},
    {"Sau tất cả", "Erik"},
    {"Có chàng trai viết lên cây", "Phan Mạnh Quỳnh"},
    {"Waiting For You", "MONO"},
    {"Không thể say", "HIEUTHUHAI"},
    {"Từng quen", "Wren Evans"},
    {"Nơi tình yêu bắt đầu", "Bùi Anh Tuấn"},
    {"Dấu mưa", "Trung Quân Idol"},
    {"Thị Mầu", "Hòa Minzy"},
    {"Đại minh tinh", "Văn Mai Hương"},
    {"Bùa yêu", "Bích Phương"},
    {"Có không giữ mất đừng tìm", "Trúc Nhân"},
    {"Trên tình bạn dưới tình yêu", "MIN"},
    {"Sao anh chưa về nhà", "AMEE"},
    {"Có ai thương em như anh", "Tóc Tiên"},
    {"Đã lỡ yêu em nhiều", "JustaTee"},
    {"Yêu 5", "Rhymastic"},
    {"Lạ lùng", "Vũ"},
    {"Nàng thơ", "Hoàng Dũng"},
    {"Thanh xuân", "Da LAB"},
    {"Mascara", "Chillies"},
    {"Chìm sâu", "MCK"},
    {"Một đêm say", "Thịnh Suy"},
    {"Thủy triều", "Quang Hùng MasterD"},
    {"Mất kết nối", "Dương Domic"},
    {"Hào quang", "RHYDER"},
    {"Bông hoa đẹp nhất", "Quân AP"},
    {"Ánh sao và bầu trời", "T.R.I"},
    {"Ngày mai người ta lấy chồng", "Thành Đạt"},
    {"Tái sinh", "Tùng Dương"},
    {"Vũ trụ có anh", "Phương Mỹ Chi"},
    {"Sóng gió", "Jack"},
    {"Mượn rượu tỏ tình", "BigDaddy"},
    {"Tìm lại bầu trời", "Tuấn Hưng"},
    {"Duyên phận", "Như Quỳnh"},
    {"Sầu tím thiệp hồng", "Quang Lê"},
    {"Giấc ngủ cô đơn", "Lệ Quyên"},
    {"Faded", "Alan Walker"},
    {"See You Again", "Charlie Puth"},
    {"Attention", "Charlie Puth"},
    {"Sugar", "Maroon 5"},
};

static void FixMisaccentedSongFromPools(std::string& song, std::string& artist) {
    std::string key = StripVietnameseAccents(song);
    if (key.empty()) return;
    struct PoolRef { const RandomSongEntry* items; size_t count; };
    const PoolRef pools[] = {
        {kGeneralPool, sizeof(kGeneralPool) / sizeof(kGeneralPool[0])},
        {kBalladPool, sizeof(kBalladPool) / sizeof(kBalladPool[0])},
        {kElectronicPool, sizeof(kElectronicPool) / sizeof(kElectronicPool[0])},
        {kChillPool, sizeof(kChillPool) / sizeof(kChillPool[0])},
        {kBoleroPool, sizeof(kBoleroPool) / sizeof(kBoleroPool[0])},
        {kKidsPool, sizeof(kKidsPool) / sizeof(kKidsPool[0])},
    };
    for (const auto& p : pools) {
        for (size_t i = 0; i < p.count; i++) {
            if (StripVietnameseAccents(p.items[i].song) == key) {
                if (song != p.items[i].song) {
                    ESP_LOGI(TAG, "Auto-fixed song accents: '%s' -> '%s'", song.c_str(), p.items[i].song);
                    song = p.items[i].song;
                }
                if (artist.empty() && p.items[i].artist[0] != '\0') {
                    artist = p.items[i].artist;
                }
                return;
            }
        }
    }
}

static bool ResolveGenericMusicQuery(std::string& song, std::string& artist, bool force_random) {
    std::string low = TrimSpaces(ToLowerAscii(song));
    if (!force_random && (!artist.empty() || !IsGenericMusicQuery(low))) {
        return false;
    }

    const char* ballad_kw[] = {"ballad", "balad", "buồn", "buon", "nhẹ", "nhe", "tình cảm", "tinh cam", "acoustic"};
    const char* edm_kw[] = {"điện tử", "dien tu", "edm", "remix", "sôi động", "soi dong", "dance", "dj", "vinahouse", "bay"};
    const char* bolero_kw[] = {"bolero", "trữ tình", "tru tinh", "nhạc vàng", "nhac vang", "quê hương", "que huong"};
    const char* chill_kw[] = {"chill", "lofi", "rap", "hip hop", "hiphop", "thư giãn", "thu gian"};
    const char* kids_kw[] = {"thiếu nhi", "thieu nhi", "trẻ em", "tre em", "em bé", "em be"};

    std::string orig = song;
    if (ContainsAny(low, ballad_kw, sizeof(ballad_kw) / sizeof(ballad_kw[0]))) {
        PickFromPool(kBalladPool, sizeof(kBalladPool) / sizeof(kBalladPool[0]), song, artist);
    } else if (ContainsAny(low, edm_kw, sizeof(edm_kw) / sizeof(edm_kw[0]))) {
        PickFromPool(kElectronicPool, sizeof(kElectronicPool) / sizeof(kElectronicPool[0]), song, artist);
    } else if (ContainsAny(low, bolero_kw, sizeof(bolero_kw) / sizeof(bolero_kw[0]))) {
        PickFromPool(kBoleroPool, sizeof(kBoleroPool) / sizeof(kBoleroPool[0]), song, artist);
    } else if (ContainsAny(low, chill_kw, sizeof(chill_kw) / sizeof(chill_kw[0]))) {
        PickFromPool(kChillPool, sizeof(kChillPool) / sizeof(kChillPool[0]), song, artist);
    } else if (ContainsAny(low, kids_kw, sizeof(kids_kw) / sizeof(kids_kw[0]))) {
        PickFromPool(kKidsPool, sizeof(kKidsPool) / sizeof(kKidsPool[0]), song, artist);
    } else {
        PickFromPool(kGeneralPool, sizeof(kGeneralPool) / sizeof(kGeneralPool[0]), song, artist);
    }

    ESP_LOGI(TAG, "Generic/Random query '%s' (force=%d) -> pick: '%s' (artist='%s')", orig.c_str(), (int)force_random, song.c_str(), artist.c_str());
    return true;
}

} // namespace

void OnlineMusic::Play(const std::string& song_name, const std::string& artist, const std::string& source, bool force_random) {
    Stop();

    current_song_ = song_name;
    current_artist_ = artist;
    NormalizeMusicQuery(current_song_, current_artist_);
    random_query_ = current_song_;
    is_random_pick_ = ResolveGenericMusicQuery(current_song_, current_artist_, force_random);
    if (!is_random_pick_) {
        FixMisaccentedSongFromPools(current_song_, current_artist_);
    }
    RecordPlayedSong(current_song_, current_artist_);
    current_source_ = source.empty() ? "zing" : source;
    stop_requested_ = false;
    resume_chat_on_stop_ = false;
    is_playing_ = true;

    ESP_LOGI(TAG, "Request to play: %s, artist: %s, source: %s",
             current_song_.c_str(), current_artist_.c_str(), current_source_.c_str());

    BaseType_t ret = xTaskCreatePinnedToCore(MusicTask, "online_music", 8192, this, 4, &task_handle_, 1);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create online_music task");
        is_playing_ = false;
    }
}

void OnlineMusic::MusicTask(void* param) {
    OnlineMusic* self = static_cast<OnlineMusic*>(param);
    bool completed_naturally = self->RunMusicTask();
    bool stopped_to_chat = !completed_naturally && self->resume_chat_on_stop_.exchange(false);
    self->task_handle_ = nullptr;
    self->is_playing_ = false;
    self->stop_requested_ = false;
    if (completed_naturally || stopped_to_chat) {
        Application::GetInstance().Schedule([stopped_to_chat]() {
            auto& app = Application::GetInstance();
            if (stopped_to_chat) {
                auto display = Board::GetInstance().GetDisplay();
                if (display) {
                    display->ShowNotification("Da tat nhac", 1500);
                }
            }
            if (app.GetDeviceState() == kDeviceStateSpeaking) {
                app.AbortSpeaking(kAbortReasonNone);
            }
            if (app.GetDeviceState() != kDeviceStateIdle && app.GetDeviceState() != kDeviceStateConnecting) {
                app.SetDeviceState(kDeviceStateIdle);
            }
            if (app.GetDeviceState() == kDeviceStateIdle) {
                app.ToggleChatState();
            }
        });
    } else {
        Application::GetInstance().Schedule([]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() != kDeviceStateIdle &&
                app.GetDeviceState() != kDeviceStateConnecting &&
                app.GetDeviceState() != kDeviceStateListening &&
                app.GetDeviceState() != kDeviceStateSpeaking) {
                app.SetDeviceState(kDeviceStateIdle);
            }
            if (app.GetDeviceState() == kDeviceStateIdle) {
                auto display = Board::GetInstance().GetDisplay();
                if (display) {
                    display->SetStatus(Lang::Strings::STANDBY);
                }
            }
        });
    }
    vTaskDelete(NULL);
}

static std::string MakeRandomDevId() {
    uint32_t r1 = esp_random();
    uint32_t r2 = esp_random();
    char buf[16];
    snprintf(buf, sizeof(buf), "%08lx%04x", (unsigned long)r1, (unsigned int)(r2 & 0xFFFF));
    return std::string(buf);
}

bool OnlineMusic::RunMusicTask() {
    std::string dev_id = MakeRandomDevId();
    std::string title = current_song_;
    std::unique_ptr<Http> stream_http;
    int status = 0;

    struct QueryAttempt {
        std::string artist;
        std::string source;
    };
    std::string alt_source = (current_source_ == "youtube") ? "zing" : "youtube";
    int max_song_tries = is_random_pick_ ? 4 : 1;

    for (int song_try = 0; song_try < max_song_tries && !stop_requested_.load(); song_try++) {
        if (song_try > 0) {
            std::string next_song = random_query_;
            std::string next_artist;
            ResolveGenericMusicQuery(next_song, next_artist, true);
            current_song_ = next_song;
            current_artist_ = next_artist;
            title = current_song_;
            RecordPlayedSong(current_song_, current_artist_);
            ESP_LOGW(TAG, "Random song unavailable, auto-retrying (%d/%d): '%s' (%s)",
                     song_try + 1, max_song_tries, current_song_.c_str(), current_artist_.c_str());
        }

        std::vector<QueryAttempt> attempts;
        attempts.push_back({current_artist_, current_source_});
        if (!current_artist_.empty()) {
            attempts.push_back({"", current_source_});
        }
        // Only spend ~6s on YouTube fallback for explicit requests or final random retry
        if (!is_random_pick_ || song_try == max_song_tries - 1) {
            attempts.push_back({current_artist_, alt_source});
            if (!current_artist_.empty()) {
                attempts.push_back({"", alt_source});
            }
        }

        for (size_t attempt = 0; attempt < attempts.size() && !stop_requested_.load(); attempt++) {
            if (attempt > 0 || song_try > 0) {
                dev_id = MakeRandomDevId();
            }
            const auto& qa = attempts[attempt];
            std::string query_url = "http://kd1006music.xiaozhi.vn:7000/stream_pcm?song=" +
                                    UrlEncode(current_song_) +
                                    "&artist=" + UrlEncode(qa.artist) +
                                    "&source=" + qa.source +
                                    "&devId=" + dev_id;

            ESP_LOGI(TAG, "Connecting to music API (attempt %u/%u): %s",
                     (unsigned)(attempt + 1), (unsigned)attempts.size(), query_url.c_str());

            auto http = std::unique_ptr<Http>(Board::GetInstance().CreateHttp());
            http->SetTimeout(10000);
            if (!http->Open("GET", query_url)) {
                ESP_LOGE(TAG, "Failed to connect to music server");
                continue;
            }

            int api_status = http->GetStatusCode();
            std::string resp = http->ReadAll();
            http->Close();

            if (stop_requested_.load()) {
                return false;
            }

            if (api_status != 200) {
                status = api_status;
                ESP_LOGW(TAG, "Music API returned HTTP %d", api_status);
                continue;
            }

            ESP_LOGI(TAG, "Music API response: %s", resp.c_str());

            cJSON* root = cJSON_Parse(resp.c_str());
            if (!root) {
                ESP_LOGE(TAG, "Invalid JSON from music server");
                continue;
            }

            cJSON* audio_url_item = cJSON_GetObjectItem(root, "audio_url");
            cJSON* title_item = cJSON_GetObjectItem(root, "title");
            if (!audio_url_item || !audio_url_item->valuestring) {
                ESP_LOGE(TAG, "No audio_url found in server response");
                cJSON_Delete(root);
                continue;
            }

            std::string audio_url = audio_url_item->valuestring;
            if (title_item && title_item->valuestring) {
                title = title_item->valuestring;
            }
            cJSON_Delete(root);

            std::string stream_url = "http://kd1006music.xiaozhi.vn:7000" + audio_url;
            if (!stream_url.empty() && stream_url.back() == '=') {
                stream_url += dev_id;
            } else if (stream_url.find("devId=") == std::string::npos) {
                stream_url += (stream_url.find('?') == std::string::npos ? "?" : "&");
                stream_url += "devId=" + dev_id;
            }

            ESP_LOGI(TAG, "Starting audio stream: %s", stream_url.c_str());

            stream_http = std::unique_ptr<Http>(Board::GetInstance().CreateHttp());
            stream_http->SetTimeout(5000);
            if (!stream_http->Open("GET", stream_url)) {
                ESP_LOGE(TAG, "Failed to connect to audio stream");
                stream_http.reset();
                continue;
            }

            status = stream_http->GetStatusCode();
            if (status == 200) {
                break;
            }
            ESP_LOGW(TAG, "Audio stream returned HTTP status: %d, trying fallback...", status);
            stream_http->Close();
            stream_http.reset();
        }
        if (stream_http && status == 200) {
            break;
        }
    }

    if (!stream_http || status != 200) {
        ESP_LOGE(TAG, "Unable to stream music (HTTP %d)", status);
        Application::GetInstance().Schedule([status]() {
            auto display = Board::GetInstance().GetDisplay();
            if (display) {
                char msg[48];
                snprintf(msg, sizeof(msg), "Loi phat nhac (%d)", status);
                display->ShowNotification(msg, 3000);
            }
        });
        return false;
    }

    // Thread-safe notification via main loop
    Application::GetInstance().Schedule([title]() {
        auto display = Board::GetInstance().GetDisplay();
        if (display) {
            display->ShowNotification(("Nhac: " + title).c_str(), 4000);
        }
    });

    // Allocate large decoder structs & 128KB buffer in 8MB PSRAM for super smooth playback!
    const size_t CHUNK_SIZE = 2048;
    const size_t STREAM_BUF_SIZE = 131072; // 128KB buffer
    const size_t PREBUFFER_SIZE = 32768;   // Pre-buffer 32KB (~2s of audio) before starting playback

    mp3dec_t* mp3d = (mp3dec_t*)heap_caps_malloc(sizeof(mp3dec_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* pcm = (int16_t*)heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t* stream_buf = (uint8_t*)heap_caps_malloc(STREAM_BUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void* scratch_buf = heap_caps_malloc(mp3dec_scratch_size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!mp3d || !pcm || !stream_buf || !scratch_buf) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM buffers for MP3 decoder");
        if (mp3d) free(mp3d);
        if (pcm) free(pcm);
        if (stream_buf) free(stream_buf);
        if (scratch_buf) free(scratch_buf);
        stream_http->Close();
        return false;
    }

    mp3dec_init(mp3d);
    mp3dec_frame_info_t info;

    // Pre-buffer audio data while waiting for TTS confirmation
    size_t buf_len = 0;
    bool eof_reached = false;
    ESP_LOGI(TAG, "Pre-buffering music stream (%u bytes)...", (unsigned)PREBUFFER_SIZE);
    while (!stop_requested_.load() && buf_len < PREBUFFER_SIZE && !eof_reached) {
        size_t to_read = std::min(CHUNK_SIZE, STREAM_BUF_SIZE - buf_len);
        int read_bytes = stream_http->Read((char*)(stream_buf + buf_len), to_read);
        if (read_bytes > 0) {
            buf_len += read_bytes;
        } else if (read_bytes == 0) {
            eof_reached = true;
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    ESP_LOGI(TAG, "Pre-buffering finished (buffered: %u bytes, eof=%d)", (unsigned)buf_len, (int)eof_reached);

    // Wait for server TTS confirmation ("Dang mo bai...") to start (if still in Listening) and finish before closing WebSocket
    bool saw_speaking = (Application::GetInstance().GetDeviceState() == kDeviceStateSpeaking);
    if (!saw_speaking && Application::GetInstance().GetDeviceState() == kDeviceStateListening) {
        int wait_tts_start = 70; // up to 3.5s for server TTS to start after MCP tool response
        while (!stop_requested_.load() && wait_tts_start-- > 0) {
            DeviceState st = Application::GetInstance().GetDeviceState();
            if (st == kDeviceStateSpeaking) {
                saw_speaking = true;
                break;
            }
            if (st != kDeviceStateListening) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    int wait_tts = 160; // up to 8s for TTS sentence to finish speaking
    while (!stop_requested_.load() && wait_tts-- > 0) {
        if (Application::GetInstance().GetDeviceState() != kDeviceStateSpeaking) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (saw_speaking && !stop_requested_.load()) {
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    if (!stop_requested_.load()) {
        // Put robot eyes to sleep (closed sleeping eyes) while enjoying music
        Application::GetInstance().Schedule([]() {
            auto& app = Application::GetInstance();
            app.CloseAudioChannel();
            if (app.GetDeviceState() == kDeviceStateListening || app.GetDeviceState() == kDeviceStateSpeaking) {
                app.SetDeviceState(kDeviceStateIdle);
            }
            auto display = Board::GetInstance().GetDisplay();
            if (display) {
                display->SetStatus(Lang::Strings::STANDBY);
            }
        });
        vTaskDelay(pdMS_TO_TICKS(60));
    }

    auto codec = Board::GetInstance().GetAudioCodec();
    if (codec && !codec->output_enabled()) {
        codec->EnableOutput(true);
    }
    const int out_sample_rate = codec ? codec->output_sample_rate() : 24000;

    std::vector<int16_t> mono;
    std::vector<int16_t> resampled;

    while (!stop_requested_.load()) {
        // Pause music while AI TTS is speaking
        if (Application::GetInstance().GetDeviceState() == kDeviceStateSpeaking) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        // Read 1 chunk when buffer has room so I2S output never stalls waiting for full refill
        if (!eof_reached && buf_len + CHUNK_SIZE <= STREAM_BUF_SIZE) {
            size_t to_read = std::min(CHUNK_SIZE, STREAM_BUF_SIZE - buf_len);
            int read_bytes = stream_http->Read((char*)(stream_buf + buf_len), to_read);
            if (read_bytes > 0) {
                buf_len += read_bytes;
            } else if (read_bytes == 0) {
                eof_reached = true;
            }
        }

        if (buf_len == 0) {
            break;
        }

        // If buffer gets too low (< 2KB) and not EOF, brief wait to avoid underrun
        if (buf_len < 2048 && !eof_reached) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        int samples = mp3dec_decode_frame_scratch(mp3d, stream_buf, buf_len, pcm, &info, scratch_buf);
        if (info.frame_bytes > 0) {
            memmove(stream_buf, stream_buf + info.frame_bytes, buf_len - info.frame_bytes);
            buf_len -= info.frame_bytes;

            if (samples > 0 && codec && !stop_requested_.load()) {
                int ch = info.channels;
                int num_samples = samples;
                mono.resize(num_samples);
                if (ch == 2) {
                    for (int i = 0; i < num_samples; i++) {
                        mono[i] = (int16_t)(((int32_t)pcm[i * 2] + (int32_t)pcm[i * 2 + 1]) / 2);
                    }
                } else {
                    for (int i = 0; i < num_samples; i++) {
                        mono[i] = pcm[i];
                    }
                }

                // Boost music loudness (~1.45x makeup gain) with soft-knee limiting so quiet MP3 RMS matches TTS without clipping
                constexpr int32_t kMusicKnee = 20000;
                constexpr int32_t kMusicHeadroom = 8000;
                for (int i = 0; i < num_samples; i++) {
                    int32_t s = (int32_t(mono[i]) * 371) >> 8;
                    int32_t abs_s = (s < 0) ? -s : s;
                    if (abs_s > kMusicKnee) {
                        int32_t excess = abs_s - kMusicKnee;
                        int32_t limited = kMusicKnee + (excess * kMusicHeadroom) / (excess + kMusicHeadroom);
                        s = (s < 0) ? -limited : limited;
                    }
                    mono[i] = (int16_t)s;
                }

                if (info.hz != out_sample_rate && info.hz > 0) {
                    int target_len = (int)((int64_t)num_samples * out_sample_rate / info.hz);
                    if (target_len > 0) {
                        resampled.resize(target_len);
                        double step = (double)info.hz / (double)out_sample_rate;
                        for (int i = 0; i < target_len; i++) {
                            double src_idx = i * step;
                            int idx0 = (int)src_idx;
                            int idx1 = idx0 + 1;
                            if (idx0 >= num_samples) idx0 = num_samples - 1;
                            if (idx1 >= num_samples) idx1 = num_samples - 1;
                            double frac = src_idx - idx0;
                            resampled[i] = (int16_t)((1.0 - frac) * mono[idx0] + frac * mono[idx1]);
                        }
                        codec->OutputData(resampled);
                    }
                } else {
                    codec->OutputData(mono);
                }
            }
        } else {
            if (eof_reached) {
                break;
            }
            if (buf_len >= STREAM_BUF_SIZE - CHUNK_SIZE) {
                memmove(stream_buf, stream_buf + 1, buf_len - 1);
                buf_len -= 1;
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
    }

    bool natural_end = !stop_requested_.load();

    free(mp3d);
    free(pcm);
    free(stream_buf);
    free(scratch_buf);
    stream_http->Close();
    ESP_LOGI(TAG, "Music playback stream ended (natural=%d).", (int)natural_end);
    return natural_end;
}
