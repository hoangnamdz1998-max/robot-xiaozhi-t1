#include "oled_display.h"
#include "font_awesome_symbols.h"
#include "assets/lang_config.h"

#include <string>
#include <algorithm>
#include <ctime>
#include <cstdlib>

#include <esp_log.h>
#include <esp_err.h>
#include <esp_lvgl_port.h>

#define TAG "OledDisplay"

OledDisplay::OledDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
    int width, int height, bool mirror_x, bool mirror_y, DisplayFonts fonts)
    : panel_io_(panel_io), panel_(panel), fonts_(fonts) {
    width_ = width;
    height_ = height;

    setenv("TZ", "ICT-7", 1);
    tzset();

    ESP_LOGI(TAG, "Initialize LVGL");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 1;
    port_cfg.timer_period_ms = 50;
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding LCD screen");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = panel_io_,
        .panel_handle = panel_,
        .control_handle = nullptr,
        .buffer_size = static_cast<uint32_t>(width_ * height_),
        .double_buffer = false,
        .trans_size = 0,
        .hres = static_cast<uint32_t>(width_),
        .vres = static_cast<uint32_t>(height_),
        .monochrome = true,
        .rotation = {
            .swap_xy = false,
            .mirror_x = mirror_x,
            .mirror_y = mirror_y,
        },
        .flags = {
            .buff_dma = 1,
            .buff_spiram = 0,
            .sw_rotate = 0,
            .full_refresh = 0,
            .direct_mode = 0,
        },
    };

    display_ = lvgl_port_add_disp(&display_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

    if (height_ == 64) {
        SetupUI_128x64();
    } else {
        SetupUI_128x32();
    }
}

OledDisplay::~OledDisplay() {
    if (anim_timer_ != nullptr) {
        lv_timer_del(anim_timer_);
    }
    if (content_ != nullptr) {
        lv_obj_del(content_);
    }
    if (status_bar_ != nullptr) {
        lv_obj_del(status_bar_);
    }
    if (side_bar_ != nullptr) {
        lv_obj_del(side_bar_);
    }
    if (container_ != nullptr) {
        lv_obj_del(container_);
    }

    if (panel_ != nullptr) {
        esp_lcd_panel_del(panel_);
    }
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
    }
    lvgl_port_deinit();
}

bool OledDisplay::Lock(int timeout_ms) {
    return lvgl_port_lock(timeout_ms);
}

void OledDisplay::Unlock() {
    lvgl_port_unlock();
}

void OledDisplay::ApplyEyeStyle() {
    if (!eye_left_ || !eye_right_) return;

    if (is_standby_) {
        // Sleeping eyes (closed horizontal lines)
        lv_obj_set_size(eye_left_, 42, 4);
        lv_obj_set_size(eye_right_, 42, 4);
        lv_obj_set_style_radius(eye_left_, 2, 0);
        lv_obj_set_style_radius(eye_right_, 2, 0);
        lv_obj_add_flag(pupil_left_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pupil_right_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(mask_left_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(mask_right_, LV_OBJ_FLAG_HIDDEN);
        if (mouth_) lv_obj_add_flag(mouth_, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    // Active eyes: big rounded rectangles with black pupils + cute smile mouth
    int w = 36, h = 32, r = 9, p_sz = 12;
    lv_obj_add_flag(mask_left_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(mask_right_, LV_OBJ_FLAG_HIDDEN);
    if (mouth_) {
        lv_obj_clear_flag(mouth_, LV_OBJ_FLAG_HIDDEN);
        lv_arc_set_bg_angles(mouth_, 15, 165);
        lv_obj_align(mouth_, LV_ALIGN_CENTER, 0, 1);
    }

    if (current_emotion_ == "angry") {
        h = 28;
        p_sz = 10;
        if (mouth_) {
            lv_arc_set_bg_angles(mouth_, 195, 345);
            lv_obj_align(mouth_, LV_ALIGN_CENTER, 0, 7);
        }
        // Angry inner-slanted mask on top of each eye
        lv_obj_clear_flag(mask_left_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(mask_right_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(mask_left_, 28, 16);
        lv_obj_set_size(mask_right_, 28, 16);
        lv_obj_align(mask_left_, LV_ALIGN_TOP_RIGHT, 6, -4);
        lv_obj_align(mask_right_, LV_ALIGN_TOP_LEFT, -6, -4);
    } else if (current_emotion_ == "happy" || current_emotion_ == "laughing" ||
               current_emotion_ == "funny" || current_emotion_ == "loving") {
        // Happy upward crescent (mask bottom half)
        h = 36;
        p_sz = 12;
        lv_obj_clear_flag(mask_left_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(mask_right_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(mask_left_, 48, 22);
        lv_obj_set_size(mask_right_, 48, 22);
        lv_obj_align(mask_left_, LV_ALIGN_BOTTOM_MID, 0, 8);
        lv_obj_align(mask_right_, LV_ALIGN_BOTTOM_MID, 0, 8);
    } else if (current_emotion_ == "sad" || current_emotion_ == "crying" || current_emotion_ == "sleepy") {
        h = 24;
        p_sz = 12;
    } else if (current_emotion_ == "surprised" || current_emotion_ == "shocked") {
        h = 48;
        p_sz = 12;
    }

    lv_obj_set_size(eye_left_, w, h);
    lv_obj_set_size(eye_right_, w, h);
    lv_obj_set_style_radius(eye_left_, r, 0);
    lv_obj_set_style_radius(eye_right_, r, 0);
    lv_obj_set_size(pupil_left_, p_sz, p_sz);
    lv_obj_set_size(pupil_right_, p_sz, p_sz);
    lv_obj_clear_flag(pupil_left_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(pupil_right_, LV_OBJ_FLAG_HIDDEN);
}

void OledDisplay::SetStatus(const char* status) {
    Display::SetStatus(status);
    if (height_ != 64 || status_bar_ == nullptr || eyes_container_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(this);
    std::string st = status ? status : "";
    bool is_clock_str = (st.size() >= 5 && st[2] == ':' && isdigit((unsigned char)st[0]));
    bool standby = (st == Lang::Strings::STANDBY || is_clock_str);
    bool wifi_cfg = (st == Lang::Strings::WIFI_CONFIG_MODE);
    is_standby_ = standby;

    if (standby || wifi_cfg) {
        // Show top bar with clock (or WiFi config title)
        lv_obj_clear_flag(status_bar_, LV_OBJ_FLAG_HIDDEN);
        if (standby && !is_clock_str) {
            time_t now = time(nullptr);
            struct tm timeinfo;
            localtime_r(&now, &timeinfo);
            if (timeinfo.tm_year >= (2024 - 1900)) {
                char buf[16];
                strftime(buf, sizeof(buf), "%H:%M", &timeinfo);
                lv_label_set_text(status_label_, buf);
            }
        }
        if (chat_message_label_ && standby) {
            lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        // Active screen (Listening / Speaking): hide top bar text, full-screen big eyes!
        lv_obj_add_flag(status_bar_, LV_OBJ_FLAG_HIDDEN);
    }
    ApplyEyeStyle();
}

void OledDisplay::SetEmotion(const char* emotion) {
    if (height_ != 64 || eye_left_ == nullptr || eye_right_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(this);
    current_emotion_ = emotion ? emotion : "neutral";
    ApplyEyeStyle();
}

void OledDisplay::SetChatMessage(const char* role, const char* content) {
    DisplayLockGuard lock(this);
    if (chat_message_label_ == nullptr) {
        return;
    }

    std::string content_str = content ? content : "";
    std::replace(content_str.begin(), content_str.end(), '\n', ' ');

    if (content_str.empty()) {
        lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(chat_message_label_, content_str.c_str());
        lv_obj_clear_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);
    }
}

void OledDisplay::UpdateAnim() {
    anim_tick_++;

    // Update clock in top bar during standby
    if (is_standby_ && status_label_ && !lv_obj_has_flag(status_bar_, LV_OBJ_FLAG_HIDDEN)) {
        if (anim_tick_ % 4 == 0) {
            time_t now = time(nullptr);
            struct tm timeinfo;
            localtime_r(&now, &timeinfo);
            if (timeinfo.tm_year >= (2024 - 1900)) {
                char buf[16];
                strftime(buf, sizeof(buf), "%H:%M", &timeinfo);
                lv_label_set_text(status_label_, buf);
            }
        }
        return;
    }

    // Animate pupils and blinking on active eyes
    if (eyes_container_ && !is_standby_) {
        int phase = anim_tick_ % 18;
        int dx = 0, dy = 0;
        if (phase < 4) { dx = 0; dy = 0; }
        else if (phase < 7) { dx = -7; dy = -2; }
        else if (phase < 10) { dx = 7; dy = -2; }
        else if (phase < 13) { dx = 0; dy = 4; }
        else { dx = 0; dy = 0; }

        if (phase == 15) {
            // Brief blink
            lv_obj_set_height(eye_left_, 4);
            lv_obj_set_height(eye_right_, 4);
            lv_obj_add_flag(pupil_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(pupil_right_, LV_OBJ_FLAG_HIDDEN);
        } else {
            if (phase == 16 || phase == 0) {
                ApplyEyeStyle();
            }
            lv_obj_align(pupil_left_, LV_ALIGN_CENTER, dx, dy);
            lv_obj_align(pupil_right_, LV_ALIGN_CENTER, dx, dy);
        }
    }
}

void OledDisplay::SetupUI_128x64() {
    DisplayLockGuard lock(this);

    auto screen = lv_screen_active();
    lv_obj_set_style_text_font(screen, fonts_.text_font, 0);
    lv_obj_set_style_text_color(screen, lv_color_black(), 0);

    /* Container */
    container_ = lv_obj_create(screen);
    lv_obj_set_size(container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_flex_flow(container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(container_, 0, 0);
    lv_obj_set_style_border_width(container_, 0, 0);
    lv_obj_set_style_pad_row(container_, 0, 0);

    /* Top status bar (visible on standby for clock / wifi config) */
    status_bar_ = lv_obj_create(container_);
    lv_obj_set_size(status_bar_, LV_HOR_RES, 16);
    lv_obj_set_style_border_width(status_bar_, 0, 0);
    lv_obj_set_style_pad_all(status_bar_, 0, 0);
    lv_obj_set_style_radius(status_bar_, 0, 0);
    lv_obj_set_flex_flow(status_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(status_bar_, 0, 0);

    network_label_ = lv_label_create(status_bar_);
    lv_label_set_text(network_label_, "");
    lv_obj_set_style_text_font(network_label_, fonts_.icon_font, 0);

    notification_label_ = lv_label_create(status_bar_);
    lv_obj_set_flex_grow(notification_label_, 1);
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = lv_label_create(status_bar_);
    lv_obj_set_flex_grow(status_label_, 1);
    lv_label_set_text(status_label_, Lang::Strings::INITIALIZING);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);

    mute_label_ = lv_label_create(status_bar_);
    lv_label_set_text(mute_label_, "");
    lv_obj_set_style_text_font(mute_label_, fonts_.icon_font, 0);

    battery_label_ = lv_label_create(status_bar_);
    lv_label_set_text(battery_label_, "");
    lv_obj_set_style_text_font(battery_label_, fonts_.icon_font, 0);

    /* Content area */
    content_ = lv_obj_create(container_);
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_radius(content_, 0, 0);
    lv_obj_set_style_pad_all(content_, 0, 0);
    lv_obj_set_style_border_width(content_, 0, 0);
    lv_obj_set_width(content_, LV_HOR_RES);
    lv_obj_set_flex_grow(content_, 1);

    /* Big rounded-rectangle eyes container */
    eyes_container_ = lv_obj_create(content_);
    lv_obj_set_size(eyes_container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_align(eyes_container_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_pad_all(eyes_container_, 0, 0);
    lv_obj_set_style_border_width(eyes_container_, 0, 0);
    lv_obj_set_scrollbar_mode(eyes_container_, LV_SCROLLBAR_MODE_OFF);

    auto make_eye = [&](int x_offset, lv_obj_t** out_pupil, lv_obj_t** out_mask) -> lv_obj_t* {
        lv_obj_t* eye = lv_obj_create(eyes_container_);
        lv_obj_set_size(eye, 36, 32);
        lv_obj_align(eye, LV_ALIGN_CENTER, x_offset, -9);
        lv_obj_set_style_radius(eye, 12, 0);
        lv_obj_set_style_bg_color(eye, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(eye, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(eye, 0, 0);
        lv_obj_set_style_pad_all(eye, 0, 0);
        lv_obj_set_scrollbar_mode(eye, LV_SCROLLBAR_MODE_OFF);

        lv_obj_t* pupil = lv_obj_create(eye);
        lv_obj_set_size(pupil, 16, 16);
        lv_obj_align(pupil, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_radius(pupil, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pupil, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(pupil, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pupil, 0, 0);
        *out_pupil = pupil;

        lv_obj_t* mask = lv_obj_create(eye);
        lv_obj_set_size(mask, 30, 18);
        lv_obj_set_style_radius(mask, 4, 0);
        lv_obj_set_style_bg_color(mask, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(mask, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(mask, 0, 0);
        lv_obj_add_flag(mask, LV_OBJ_FLAG_HIDDEN);
        *out_mask = mask;
        return eye;
    };

    eye_left_ = make_eye(-36, &pupil_left_, &mask_left_);
    eye_right_ = make_eye(36, &pupil_right_, &mask_right_);

    /* Cute U-shaped smile mouth between the eyes */
    mouth_ = lv_arc_create(eyes_container_);
    lv_obj_set_size(mouth_, 24, 16);
    lv_obj_align(mouth_, LV_ALIGN_CENTER, 0, 10);
    lv_arc_set_bg_angles(mouth_, 15, 165);
    lv_arc_set_value(mouth_, 0);
    lv_obj_remove_style(mouth_, nullptr, LV_PART_KNOB);
    lv_obj_remove_style(mouth_, nullptr, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(mouth_, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_arc_width(mouth_, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(mouth_, true, LV_PART_MAIN);

    /* Bottom subtitle / Bluetooth scan list (only shown when text is non-empty) */
    chat_message_label_ = lv_label_create(content_);
    lv_label_set_text(chat_message_label_, "");
    lv_label_set_long_mode(chat_message_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(chat_message_label_, LV_HOR_RES);
    lv_obj_align(chat_message_label_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(chat_message_label_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(chat_message_label_, LV_OPA_COVER, 0);
    lv_obj_add_flag(chat_message_label_, LV_OBJ_FLAG_HIDDEN);

    static lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_delay(&a, 800);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_obj_set_style_anim(chat_message_label_, &a, LV_PART_MAIN);
    lv_obj_set_style_anim_duration(chat_message_label_, lv_anim_speed_clamped(45, 300, 60000), LV_PART_MAIN);

    anim_timer_ = lv_timer_create([](lv_timer_t* t) {
        static_cast<OledDisplay*>(lv_timer_get_user_data(t))->UpdateAnim();
    }, 250, this);

    /* Low battery popup */
    low_battery_popup_ = lv_obj_create(screen);
    lv_obj_set_scrollbar_mode(low_battery_popup_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(low_battery_popup_, LV_HOR_RES * 0.9, fonts_.text_font->line_height * 2);
    lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(low_battery_popup_, lv_color_black(), 0);
    lv_obj_set_style_radius(low_battery_popup_, 10, 0);
    low_battery_label_ = lv_label_create(low_battery_popup_);
    lv_label_set_text(low_battery_label_, Lang::Strings::BATTERY_NEED_CHARGE);
    lv_obj_set_style_text_color(low_battery_label_, lv_color_white(), 0);
    lv_obj_center(low_battery_label_);
    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
}

void OledDisplay::SetupUI_128x32() {
    SetupUI_128x64();
}
