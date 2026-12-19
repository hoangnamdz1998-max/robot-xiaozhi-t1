#include "web_tools.h"
#include "board.h"
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <cJSON.h>
#include <sstream>
#include <iomanip>
#include <memory>
#include <cstdio>

#define TAG "WebTools"

namespace WebTools {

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

static std::string HttpGet(const std::string& url, int timeout_ms = 8000, size_t max_bytes = 10240) {
    auto http = std::unique_ptr<Http>(Board::GetInstance().CreateHttp());
    http->SetTimeout(timeout_ms);
    http->SetHeader("User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36");
    if (!http->Open("GET", url)) {
        ESP_LOGE(TAG, "Failed to open URL: %s", url.c_str());
        return "";
    }
    int status = http->GetStatusCode();
    if (status < 200 || status >= 300) {
        ESP_LOGE(TAG, "HTTP status %d for %s", status, url.c_str());
        http->Close();
        return "";
    }
    std::string body;
    char* psram_buf = (char*)heap_caps_malloc(max_bytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!psram_buf) {
        http->Close();
        return "";
    }
    size_t total_read = 0;
    while (total_read < max_bytes) {
        size_t to_read = (max_bytes - total_read) > 1024 ? 1024 : (max_bytes - total_read);
        int r = http->Read(psram_buf + total_read, to_read);
        if (r <= 0) break;
        total_read += r;
    }
    psram_buf[total_read] = '\0';
    body.assign(psram_buf, total_read);
    free(psram_buf);
    http->Close();
    ESP_LOGI(TAG, "HTTP %d, read %d bytes from %s", status, (int)body.size(), url.c_str());
    return body;
}

static const char* WeatherCodeToVi(int code) {
    if (code == 0) return "Trời quang đãng";
    if (code <= 3) return "Có mây";
    if (code == 45 || code == 48) return "Có sương mù";
    if (code >= 51 && code <= 55) return "Mưa phùn nhẹ";
    if (code >= 61 && code <= 65) return "Có mưa";
    if (code >= 80 && code <= 82) return "Mưa rào";
    if (code >= 95) return "Có dông bão";
    return "Thời tiết ổn định";
}

std::string GetWeather(const std::string& city) {
    std::string target = city.empty() ? "Hà Nội" : city;
    std::string geo_url = "http://geocoding-api.open-meteo.com/v1/search?name=" +
                          UrlEncode(target) + "&count=1&language=vi";
    std::string geo_resp = HttpGet(geo_url);
    if (geo_resp.empty()) {
        return "Không kết nối được dịch vụ thời tiết lúc này.";
    }

    cJSON* geo = cJSON_Parse(geo_resp.c_str());
    if (!geo) return "Lỗi phân tích dữ liệu vị trí.";

    cJSON* results = cJSON_GetObjectItem(geo, "results");
    if (!results || cJSON_GetArraySize(results) == 0) {
        cJSON_Delete(geo);
        return "Không tìm thấy địa điểm: " + target;
    }

    cJSON* first = cJSON_GetArrayItem(results, 0);
    double lat = cJSON_GetObjectItem(first, "latitude")->valuedouble;
    double lon = cJSON_GetObjectItem(first, "longitude")->valuedouble;
    cJSON* name_item = cJSON_GetObjectItem(first, "name");
    std::string city_name = (name_item && name_item->valuestring) ? name_item->valuestring : target;
    cJSON_Delete(geo);

    char wx_url[256];
    snprintf(wx_url, sizeof(wx_url),
             "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m"
             "&daily=temperature_2m_max,temperature_2m_min&timezone=Asia%%2FBangkok&forecast_days=1",
             lat, lon);

    std::string wx_resp = HttpGet(wx_url);
    if (wx_resp.empty()) {
        return "Không lấy được dự báo thời tiết cho " + city_name;
    }

    cJSON* wx = cJSON_Parse(wx_resp.c_str());
    if (!wx) return "Lỗi dữ liệu thời tiết.";

    cJSON* cur = cJSON_GetObjectItem(wx, "current");
    cJSON* daily = cJSON_GetObjectItem(wx, "daily");
    if (!cur) {
        cJSON_Delete(wx);
        return "Không có dữ liệu thời tiết hiện tại.";
    }

    double temp = cJSON_GetObjectItem(cur, "temperature_2m")->valuedouble;
    int hum = cJSON_GetObjectItem(cur, "relative_humidity_2m")->valueint;
    int code = cJSON_GetObjectItem(cur, "weather_code")->valueint;
    double wind = cJSON_GetObjectItem(cur, "wind_speed_10m")->valuedouble;

    double tmin = temp, tmax = temp;
    if (daily) {
        cJSON* min_arr = cJSON_GetObjectItem(daily, "temperature_2m_min");
        cJSON* max_arr = cJSON_GetObjectItem(daily, "temperature_2m_max");
        if (min_arr && cJSON_GetArraySize(min_arr) > 0) tmin = cJSON_GetArrayItem(min_arr, 0)->valuedouble;
        if (max_arr && cJSON_GetArraySize(max_arr) > 0) tmax = cJSON_GetArrayItem(max_arr, 0)->valuedouble;
    }
    cJSON_Delete(wx);

    char out[256];
    snprintf(out, sizeof(out),
             "Thời tiết tại %s: %s, nhiệt độ hiện tại %.1f°C (thấp nhất %.1f°C, cao nhất %.1f°C), độ ẩm %d%%, gió %.1f km/h.",
             city_name.c_str(), WeatherCodeToVi(code), temp, tmin, tmax, hum, wind);
    return std::string(out);
}

std::string GetGoldPrice() {
    std::string resp = HttpGet("https://edge-api.pnj.io/ecom-frontend/v1/get-gold-price?zone=00", 8000, 8192);
    if (!resp.empty()) {
        cJSON* root = cJSON_Parse(resp.c_str());
        if (root) {
            cJSON* data = cJSON_GetObjectItem(root, "data");
            if (data && cJSON_IsArray(data)) {
                std::ostringstream oss;
                oss << "Giá vàng hôm nay (PNJ/SJC): ";
                int count = 0;
                cJSON* item = nullptr;
                cJSON_ArrayForEach(item, data) {
                    cJSON* masp = cJSON_GetObjectItem(item, "masp");
                    cJSON* tensp = cJSON_GetObjectItem(item, "tensp");
                    cJSON* giamua = cJSON_GetObjectItem(item, "giamua");
                    cJSON* giaban = cJSON_GetObjectItem(item, "giaban");
                    if (!masp || !masp->valuestring || !giamua || !giaban) continue;
                    std::string code = masp->valuestring;
                    if (code == "SJC" || code == "N24K") {
                        double buy_luong = giamua->valuedouble / 100.0;
                        double sell_luong = giaban->valuedouble / 100.0;
                        char buf[160];
                        snprintf(buf, sizeof(buf), "%s: mua vào %.2f triệu/lượng, bán ra %.2f triệu/lượng. ",
                                 tensp && tensp->valuestring ? tensp->valuestring : code.c_str(),
                                 buy_luong, sell_luong);
                        oss << buf;
                        count++;
                    }
                }
                cJSON_Delete(root);
                if (count > 0) return oss.str();
            } else {
                cJSON_Delete(root);
            }
        }
    }
    return WebSearch("giá vàng SJC PNJ 9999 hôm nay mua vào bán ra");
}

static void Utf8SafeTruncate(std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return;
    size_t len = max_bytes;
    while (len > 0 && (((unsigned char)s[len]) & 0xC0) == 0x80) {
        len--;
    }
    s.resize(len);
}

std::string SearchWikipedia(const std::string& query) {
    if (query.empty()) return "Vui lòng cho biết từ khóa cần tra cứu.";

    std::string search_url = "https://vi.wikipedia.org/w/api.php?action=query&list=search&srsearch=" +
                             UrlEncode(query) + "&format=json&utf8=1&srlimit=1";
    std::string search_resp = HttpGet(search_url, 8000, 4096);
    if (search_resp.empty()) {
        return "Không kết nối được Wikipedia tiếng Việt.";
    }

    cJSON* root = cJSON_Parse(search_resp.c_str());
    if (!root) return "Lỗi phân tích kết quả Wikipedia.";

    cJSON* q = cJSON_GetObjectItem(root, "query");
    cJSON* sr = q ? cJSON_GetObjectItem(q, "search") : nullptr;
    if (!sr || cJSON_GetArraySize(sr) == 0) {
        cJSON_Delete(root);
        return "Không tìm thấy bài viết trên Wikipedia tiếng Việt cho: " + query;
    }

    cJSON* first = cJSON_GetArrayItem(sr, 0);
    cJSON* title_item = cJSON_GetObjectItem(first, "title");
    std::string title = (title_item && title_item->valuestring) ? title_item->valuestring : "";
    cJSON_Delete(root);

    if (title.empty()) return "Không tìm thấy tiêu đề bài viết.";

    std::string api_title = title;
    for (char& c : api_title) {
        if (c == ' ') c = '_';
    }
    std::string sum_url = "https://vi.wikipedia.org/api/rest_v1/page/summary/" + UrlEncode(api_title);
    std::string sum_resp = HttpGet(sum_url, 8000, 8192);
    if (sum_resp.empty()) {
        return "Tìm thấy mục '" + title + "' nhưng không tải được nội dung tóm tắt.";
    }

    cJSON* sum_json = cJSON_Parse(sum_resp.c_str());
    if (!sum_json) return "Lỗi đọc tóm tắt Wikipedia.";

    cJSON* ext = cJSON_GetObjectItem(sum_json, "extract");
    std::string extract = (ext && ext->valuestring) ? ext->valuestring : "";
    cJSON_Delete(sum_json);

    if (extract.size() > 600) {
        Utf8SafeTruncate(extract, 600);
        extract += "...";
    }
    return "Theo Wikipedia tiếng Việt (" + title + "): " + extract;
}

static std::string StripHtmlAndDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool in_tag = false;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '<') {
            in_tag = true;
            continue;
        }
        if (in[i] == '>') {
            in_tag = false;
            continue;
        }
        if (!in_tag) {
            if (in.compare(i, 5, "&amp;") == 0) { out += '&'; i += 4; }
            else if (in.compare(i, 6, "&quot;") == 0) { out += '"'; i += 5; }
            else if (in.compare(i, 4, "&lt;") == 0) { out += '<'; i += 3; }
            else if (in.compare(i, 4, "&gt;") == 0) { out += '>'; i += 3; }
            else if (in.compare(i, 6, "&nbsp;") == 0) { out += ' '; i += 5; }
            else out += in[i];
        }
    }
    return out;
}

std::string WebSearch(const std::string& query) {
    if (query.empty()) return "Vui lòng cung cấp nội dung cần tìm kiếm.";

    std::string url = "https://news.google.com/rss/search?q=" + UrlEncode(query) + "&hl=vi&gl=VN&ceid=VN:vi";
    std::string xml = HttpGet(url, 8000, 16384);
    if (xml.empty() || xml.find("<item>") == std::string::npos) {
        url = "https://www.bing.com/search?q=" + UrlEncode(query) + "&format=rss";
        xml = HttpGet(url, 8000, 10240);
    }
    if (xml.empty()) {
        return "Không tìm kiếm được thông tin trên Internet lúc này.";
    }

    bool is_gnews = (url.find("news.google.com") != std::string::npos);
    std::ostringstream oss;
    oss << "Thông tin thực tế mới nhất từ Internet (BẮT BUỘC dùng dữ liệu này để trả lời, KHÔNG dùng kiến thức cũ): ";
    size_t pos = 0;
    int count = 0;
    while (count < 8) {
        size_t item_start = xml.find("<item>", pos);
        if (item_start == std::string::npos) break;
        size_t item_end = xml.find("</item>", item_start);
        if (item_end == std::string::npos) break;

        std::string item = xml.substr(item_start, item_end - item_start);
        std::string title, desc;

        size_t ts = item.find("<title>");
        size_t te = item.find("</title>");
        if (ts != std::string::npos && te != std::string::npos && te > ts + 7) {
            title = StripHtmlAndDecode(item.substr(ts + 7, te - (ts + 7)));
        }

        if (!is_gnews) {
            size_t ds = item.find("<description>");
            size_t de = item.find("</description>");
            if (ds != std::string::npos && de != std::string::npos && de > ds + 13) {
                desc = StripHtmlAndDecode(item.substr(ds + 13, de - (ds + 13)));
                if (desc.size() > 200) {
                    Utf8SafeTruncate(desc, 200);
                    desc += "...";
                }
            }
        }

        if (!title.empty()) {
            count++;
            oss << "[" << count << "] " << title;
            if (!desc.empty()) oss << " - " << desc;
            oss << ". ";
        }
        pos = item_end + 7;
    }

    if (count == 0) {
        return "Không tìm thấy kết quả phù hợp cho: " + query;
    }
    return oss.str();
}

} // namespace WebTools
