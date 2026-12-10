#ifndef __ROBOT_CONFIG_SERVER_H__
#define __ROBOT_CONFIG_SERVER_H__

#include <esp_http_server.h>
#include <esp_log.h>
#include <algorithm>
#include <cstring>
#include <vector>
#include "settings.h"
#include "motor_controller.h"

#define WEB_TAG "RobotWebConfig"

class RobotConfigServer {
private:
    httpd_handle_t server_ = nullptr;
    MotorController* motor_ = nullptr;

    static esp_err_t IndexHandler(httpd_req_t *req) {
        Settings settings("robot_cfg", false);
        int inv_l = settings.GetInt("inv_l", 0);
        int inv_r = settings.GetInt("inv_r", 0);
        int swap_lr = settings.GetInt("swap_lr", 0);
        int screen_type = settings.GetInt("screen_type", 1); // 0: OLED 0.96, 1: OLED 1.3 (Mặc định), 2: ST7735 Dọc, 3: ST7735 Ngang, 4: OLED 1.3 SH1106
        int inv_color = settings.GetInt("inv_color", 0);
        int wake_thresh = settings.GetInt("wake_thresh", 55); // 45: Rất nhạy, 55: Nhạy cao (Mặc định), 65: Cân bằng, 75: Ít nhầm
        int mic_gain = settings.GetInt("mic_gain", 100);      // 75..160 (%)

        std::vector<char> resp(5120);
        snprintf(resp.data(), resp.size(),
            "<!DOCTYPE html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Cấu Hình Robot Xiaozhi T1</title>"
            "<style>"
            "body{font-family:system-ui,-apple-system,sans-serif;background:#121826;color:#e2e8f0;padding:20px;max-width:480px;margin:auto}"
            "h2{color:#38bdf8;text-align:center;margin-bottom:8px}"
            ".card{background:#1e293b;border-radius:12px;padding:16px;margin-bottom:16px;box-shadow:0 4px 6px -1px rgba(0,0,0,0.3)}"
            "h3{color:#94a3b8;margin-top:0;font-size:16px;border-bottom:1px solid #334155;padding-bottom:8px}"
            ".row{display:flex;justify-content:space-between;align-items:center;margin:12px 0;gap:8px}"
            "label{font-size:15px}"
            "select,input[type=checkbox]{accent-color:#0284c7;cursor:pointer}"
            "select{background:#0f172a;color:#f8fafc;padding:8px 12px;border:1px solid #475569;border-radius:8px;max-width:240px}"
            ".btn-grid{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-top:12px}"
            "button{background:#0284c7;color:#fff;border:none;border-radius:8px;padding:10px;font-weight:600;cursor:pointer;transition:background .2s}"
            "button:hover{background:#0369a1}"
            ".btn-stop{background:#ef4444}.btn-stop:hover{background:#dc2626}"
            ".btn-save{background:#10b981;width:100%%;padding:12px;font-size:16px}.btn-save:hover{background:#059669}"
            "</style></head><body>"
            "<h2>🤖 Robot Xiaozhi T1</h2>"
            "<div class='card'><h3>⚙️ Tùy Chỉnh Động Cơ (Hàn Dây Ngược)</h3>"
            "<form action='/save' method='POST'>"
            "<div class='row'><label>Đảo chiều Bánh Trái</label><input type='checkbox' name='inv_l' value='1' %s></div>"
            "<div class='row'><label>Đảo chiều Bánh Phải</label><input type='checkbox' name='inv_r' value='1' %s></div>"
            "<div class='row'><label>Đổi vị trí Bánh Trái &harr; Phải</label><input type='checkbox' name='swap_lr' value='1' %s></div>"
            "<h3>📺 Tùy Chỉnh Màn Hình Hiển Thị</h3>"
            "<div class='row'><label>Loại màn hình:</label>"
            "<select name='screen_type'>"
            "<option value='0' %s>OLED 0.96\" SSD1306 (I2C)</option>"
            "<option value='1' %s>OLED 1.3\" (I2C - Mặc định)</option>"
            "<option value='2' %s>TFT ST7735 1.8\" (Dọc 128x160)</option>"
            "<option value='3' %s>TFT ST7735 1.8\" (Ngang 160x128)</option>"
            "<option value='4' %s>OLED 1.3\" SH1106 (Nếu bị lệch viền)</option>"
            "</select></div>"
            "<div class='row'><label>Đảo màu TFT (Invert Color)</label><input type='checkbox' name='inv_color' value='1' %s></div>"
            "<h3>🎙️ Tối Ưu Gọi \"Hi Lily\" &amp; Micro</h3>"
            "<div class='row'><label>Độ nhạy đánh thức:</label>"
            "<select name='wake_thresh'>"
            "<option value='45' %s>Rất nhạy (45%% - Gọi xa/nhẹ)</option>"
            "<option value='55' %s>Nhạy cao (55%% - Khuyên dùng)</option>"
            "<option value='65' %s>Cân bằng (65%%)</option>"
            "<option value='75' %s>Khắt khe (75%% - Ít nhận nhầm)</option>"
            "</select></div>"
            "<div class='row'><label>Khuếch đại Mic INMP441:</label>"
            "<select name='mic_gain'>"
            "<option value='75' %s>75%% (Nói rất gần)</option>"
            "<option value='100' %s>100%% (Chuẩn - Khuyên dùng)</option>"
            "<option value='130' %s>130%% (Phòng rộng / Xa 1-2m)</option>"
            "<option value='160' %s>160%% (Nói nhỏ / Rất xa)</option>"
            "</select></div>"
            "<button type='submit' class='btn-save'>💾 LƯU CẤU HÌNH &amp; KHỞI ĐỘNG LẠI</button>"
            "</form></div>"
            "<div class='card'><h3>🎮 Chạy Thử Bánh Xe (Test Động Cơ)</h3>"
            "<div class='btn-grid'>"
            "<button onclick=\"fetch('/test?cmd=fw')\">⬆️ Tiến Tới</button>"
            "<button onclick=\"fetch('/test?cmd=bw')\">⬇️ Lùi Lại</button>"
            "<button onclick=\"fetch('/test?cmd=left')\">⬅️ Cua Trái</button>"
            "<button onclick=\"fetch('/test?cmd=right')\">➡️ Cua Phải</button>"
            "</div><button class='btn-stop' style='width:100%%;margin-top:8px' onclick=\"fetch('/test?cmd=stop')\">⏹️ DỪNG LẠI</button>"
            "</div></body></html>",
            inv_l ? "checked" : "",
            inv_r ? "checked" : "",
            swap_lr ? "checked" : "",
            screen_type == 0 ? "selected" : "",
            screen_type == 1 ? "selected" : "",
            screen_type == 2 ? "selected" : "",
            screen_type == 3 ? "selected" : "",
            screen_type == 4 ? "selected" : "",
            inv_color ? "checked" : "",
            wake_thresh <= 48 ? "selected" : "",
            (wake_thresh > 48 && wake_thresh <= 60) ? "selected" : "",
            (wake_thresh > 60 && wake_thresh <= 70) ? "selected" : "",
            wake_thresh > 70 ? "selected" : "",
            mic_gain <= 85 ? "selected" : "",
            (mic_gain > 85 && mic_gain <= 115) ? "selected" : "",
            (mic_gain > 115 && mic_gain <= 145) ? "selected" : "",
            mic_gain > 145 ? "selected" : ""
        );

        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_send(req, resp.data(), HTTPD_RESP_USE_STRLEN);
    }

    static esp_err_t SaveHandler(httpd_req_t *req) {
        char buf[384];
        int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
        if (ret <= 0) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
        buf[ret] = '\0';

        bool inv_l = (strstr(buf, "inv_l=1") != nullptr);
        bool inv_r = (strstr(buf, "inv_r=1") != nullptr);
        bool swap_lr = (strstr(buf, "swap_lr=1") != nullptr);
        bool inv_color = (strstr(buf, "inv_color=1") != nullptr);
        int screen_type = 1;
        char *p_screen = strstr(buf, "screen_type=");
        if (p_screen) {
            screen_type = atoi(p_screen + 12);
        }

        int wake_thresh = 55;
        char *p_wake = strstr(buf, "wake_thresh=");
        if (p_wake) {
            wake_thresh = std::clamp(atoi(p_wake + 12), 40, 90);
        }

        int mic_gain = 100;
        char *p_gain = strstr(buf, "mic_gain=");
        if (p_gain) {
            mic_gain = std::clamp(atoi(p_gain + 9), 50, 250);
        }

        Settings settings("robot_cfg", true);
        settings.SetInt("inv_l", inv_l ? 1 : 0);
        settings.SetInt("inv_r", inv_r ? 1 : 0);
        settings.SetInt("swap_lr", swap_lr ? 1 : 0);
        settings.SetInt("inv_color", inv_color ? 1 : 0);
        settings.SetInt("screen_type", screen_type);
        settings.SetInt("wake_thresh", wake_thresh);
        settings.SetInt("mic_gain", mic_gain);

        const char *resp = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
            "<meta http-equiv='refresh' content='4;url=/'>"
            "<style>body{background:#121826;color:#38bdf8;font-family:sans-serif;text-align:center;padding-top:50px}</style>"
            "</head><body><h2>✅ Đã lưu cấu hình!</h2><p>Robot đang khởi động lại trong 4 giây...</p></body></html>";

        httpd_resp_set_type(req, "text/html; charset=utf-8");
        httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);

        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
        return ESP_OK;
    }

    static esp_err_t TestHandler(httpd_req_t *req) {
        char uri[64];
        if (httpd_req_get_url_query_str(req, uri, sizeof(uri)) == ESP_OK) {
            RobotConfigServer* self = (RobotConfigServer*)req->user_ctx;
            if (self && self->motor_) {
                if (strstr(uri, "cmd=fw")) self->motor_->MoveForward(1000);
                else if (strstr(uri, "cmd=bw")) self->motor_->MoveBackward(1000);
                else if (strstr(uri, "cmd=left")) self->motor_->TurnLeft(500);
                else if (strstr(uri, "cmd=right")) self->motor_->TurnRight(500);
                else if (strstr(uri, "cmd=stop")) self->motor_->Stop();
            }
        }
        httpd_resp_send(req, "OK", 2);
        return ESP_OK;
    }

public:
    RobotConfigServer(MotorController* motor) : motor_(motor) {}

    bool Start(uint16_t port = 8080) {
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        config.server_port = port;
        config.ctrl_port = port + 1;
        config.stack_size = 6144;

        if (httpd_start(&server_, &config) == ESP_OK) {
            httpd_uri_t index_uri = {
                .uri       = "/",
                .method    = HTTP_GET,
                .handler   = IndexHandler,
                .user_ctx  = this
            };
            httpd_register_uri_handler(server_, &index_uri);

            httpd_uri_t save_uri = {
                .uri       = "/save",
                .method    = HTTP_POST,
                .handler   = SaveHandler,
                .user_ctx  = this
            };
            httpd_register_uri_handler(server_, &save_uri);

            httpd_uri_t test_uri = {
                .uri       = "/test",
                .method    = HTTP_GET,
                .handler   = TestHandler,
                .user_ctx  = this
            };
            httpd_register_uri_handler(server_, &test_uri);

            ESP_LOGI(WEB_TAG, "Robot Web Config Server started on port %d", port);
            return true;
        }
        return false;
    }
};

#endif // __ROBOT_CONFIG_SERVER_H__
