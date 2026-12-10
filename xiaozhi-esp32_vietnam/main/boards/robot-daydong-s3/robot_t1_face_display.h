#ifndef __ROBOT_T1_FACE_DISPLAY_H__
#define __ROBOT_T1_FACE_DISPLAY_H__

#include "display/lcd_display.h"
#include "display/oled_display.h"
#include <esp_log.h>
#include <esp_random.h>
#include <string>

#define FACE_TAG "RobotT1Face"

/**
 * @brief Bộ hiển thị biểu cảm Robot Tank Xiaozhi T1 cho Màn hình màu TFT ST7735 (128x160 / 160x128)
 * Tính năng sống động:
 * - Đôi mắt to tròn phát sáng màu Cyan (Xanh Neon) có đốm sáng trắng lấp lánh (catchlight).
 * - 2 má hồng với 3 vạch gạch nhỏ xinh xắn.
 * - Khuôn miệng mèo hình chữ 'ω' (:3).
 * - CHỚP MẮT TỰ NHIÊN: Chớp đơn (Single Blink) và Chớp kép (Double Blink) tuần hoàn.
 * - NGÓ QUA LẠI (Look Around / Glance): Mắt liếc sang trái / sang phải mượt mà, giữ góc nhìn rồi quay lại giữa.
 * - Tự động thay đổi biểu cảm linh hoạt theo trạng thái hội thoại của trợ lý ảo AI.
 */
class RobotT1FaceDisplay : public SpiLcdDisplay {
private:
    lv_obj_t* face_box_ = nullptr;
    lv_obj_t* eye_left_ = nullptr;
    lv_obj_t* highlight_left_ = nullptr;
    lv_obj_t* eye_right_ = nullptr;
    lv_obj_t* highlight_right_ = nullptr;
    lv_obj_t* blush_left_ = nullptr;
    lv_obj_t* blush_right_ = nullptr;
    lv_obj_t* mouth_box_ = nullptr;
    lv_obj_t* mouth_left_ = nullptr;
    lv_obj_t* mouth_right_ = nullptr;

    lv_timer_t* idle_timer_ = nullptr;
    std::string current_emotion_ = "neutral";
    bool media_overlay_active_ = false;

    void CancelEyeAnimations() {
        if (eye_left_) lv_anim_del(eye_left_, nullptr);
        if (eye_right_) lv_anim_del(eye_right_, nullptr);
        lv_anim_del(this, nullptr);
    }

    int eye_w_ = 28;
    int eye_h_ = 34;
    int eye_dist_ = 46;
    int hl_size_ = 7;
    int mouth_w_ = 9;
    int mouth_h_ = 8;
    int blush_h_ = 6;
    int blush_gap_ = 4;
    int face_offset_y_ = -8;
    int glance_dist_ = 10;

    lv_color_t color_cyan_ = lv_color_hex(0x00E5FF);
    lv_color_t color_pink_ = lv_color_hex(0xFF6B8B);
    lv_color_t color_white_ = lv_color_hex(0xFFFFFF);
    lv_color_t color_black_ = lv_color_hex(0x000000);

    // Cập nhật tọa độ mắt khi ngó qua lại
    void UpdateEyePositions(int dx, int dy) {
        if (!eye_left_ || !eye_right_) return;
        lv_obj_align(eye_left_, LV_ALIGN_CENTER, -eye_dist_ / 2 + dx, -4 + dy);
        lv_obj_align(eye_right_, LV_ALIGN_CENTER, eye_dist_ / 2 + dx, -4 + dy);

        // Hiệu ứng 3D: Đồng tử đốm sáng trắng dịch chuyển theo hướng nhìn
        int hl_x = (dx > 0) ? 0 : (dx < 0 ? -2 : -1);
        if (highlight_left_) lv_obj_align(highlight_left_, LV_ALIGN_TOP_RIGHT, hl_x, 1);
        if (highlight_right_) lv_obj_align(highlight_right_, LV_ALIGN_TOP_RIGHT, hl_x, 1);
    }

    // Hiệu ứng chớp mắt (đơn hoặc kép)
    void TriggerBlink(bool is_double = false) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a1;
        lv_anim_init(&a1);
        lv_anim_set_var(&a1, eye_left_);
        lv_anim_set_values(&a1, eye_h_, 2);
        lv_anim_set_duration(&a1, 95);
        lv_anim_set_reverse_duration(&a1, 95);
        if (is_double) {
            lv_anim_set_repeat_count(&a1, 2);
            lv_anim_set_repeat_delay(&a1, 60);
        }
        lv_anim_set_exec_cb(&a1, [](void* var, int32_t v) {
            lv_obj_set_height((lv_obj_t*)var, v);
        });
        lv_anim_start(&a1);

        lv_anim_t a2;
        lv_anim_init(&a2);
        lv_anim_set_var(&a2, eye_right_);
        lv_anim_set_values(&a2, eye_h_, 2);
        lv_anim_set_duration(&a2, 95);
        lv_anim_set_reverse_duration(&a2, 95);
        if (is_double) {
            lv_anim_set_repeat_count(&a2, 2);
            lv_anim_set_repeat_delay(&a2, 60);
        }
        lv_anim_set_exec_cb(&a2, [](void* var, int32_t v) {
            lv_obj_set_height((lv_obj_t*)var, v);
        });
        lv_anim_start(&a2);
    }

    // Hiệu ứng ngó sang TRÁI
    void GlanceLeft(int distance = 10, uint32_t hold_ms = 800) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, this);
        lv_anim_set_values(&a, 0, -distance);
        lv_anim_set_duration(&a, 180);
        lv_anim_set_reverse_delay(&a, hold_ms);
        lv_anim_set_reverse_duration(&a, 180);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
        lv_anim_set_exec_cb(&a, [](void* var, int32_t val) {
            auto* self = static_cast<RobotT1FaceDisplay*>(var);
            self->UpdateEyePositions(val, 0);
        });
        lv_anim_start(&a);
    }

    // Hiệu ứng ngó sang PHẢI
    void GlanceRight(int distance = 10, uint32_t hold_ms = 800) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, this);
        lv_anim_set_values(&a, 0, distance);
        lv_anim_set_duration(&a, 180);
        lv_anim_set_reverse_delay(&a, hold_ms);
        lv_anim_set_reverse_duration(&a, 180);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
        lv_anim_set_exec_cb(&a, [](void* var, int32_t val) {
            auto* self = static_cast<RobotT1FaceDisplay*>(var);
            self->UpdateEyePositions(val, 0);
        });
        lv_anim_start(&a);
    }

    // Timer tự động thực hiện hành động ngẫu nhiên khi rảnh rỗi (Idle Behavior)
    static void IdleTimerCallback(lv_timer_t* timer) {
        auto* self = static_cast<RobotT1FaceDisplay*>(lv_timer_get_user_data(timer));
        if (!self || !self->face_box_ || self->media_overlay_active_) return;

        // Chỉ chớp mắt và ngó qua lại khi đang ở trạng thái mặc định/rảnh rỗi
        if (self->current_emotion_ == "neutral" || self->current_emotion_ == "idle" || self->current_emotion_ == "staticstate") {
            uint32_t r = esp_random() % 100;
            if (r < 35) {
                // 35% xác suất: Chớp mắt đơn tự nhiên
                self->TriggerBlink(false);
            } else if (r < 50) {
                // 15% xác suất: Chớp mắt kép tinh nghịch
                self->TriggerBlink(true);
            } else if (r < 75) {
                // 25% xác suất: Ngó sang TRÁI
                self->GlanceLeft(self->glance_dist_, 750 + (esp_random() % 300));
            } else {
                // 25% xác suất: Ngó sang PHẢI
                self->GlanceRight(self->glance_dist_, 750 + (esp_random() % 300));
            }
        }
    }

    void SetupTankFaceUI() {
        DisplayLockGuard lock(this);

        if (emoji_label_) lv_obj_add_flag(emoji_label_, LV_OBJ_FLAG_HIDDEN);
        if (emoji_image_) lv_obj_add_flag(emoji_image_, LV_OBJ_FLAG_HIDDEN);

        if (width_ > height_) {
            // Chế độ ngang (160x128)
            eye_w_ = 32;
            eye_h_ = 36;
            eye_dist_ = 54;
            hl_size_ = 8;
            mouth_w_ = 10;
            mouth_h_ = 8;
            blush_h_ = 6;
            blush_gap_ = 5;
            face_offset_y_ = -6;
            glance_dist_ = 12;
        } else {
            // Chế độ dọc (128x160)
            eye_w_ = 28;
            eye_h_ = 34;
            eye_dist_ = 46;
            hl_size_ = 7;
            mouth_w_ = 9;
            mouth_h_ = 8;
            blush_h_ = 6;
            blush_gap_ = 4;
            face_offset_y_ = -10;
            glance_dist_ = 9;
        }

        face_box_ = lv_obj_create(content_);
        lv_obj_set_size(face_box_, width_, eye_h_ + blush_h_ + mouth_h_ + 24);
        lv_obj_set_style_bg_opa(face_box_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(face_box_, 0, 0);
        lv_obj_set_style_pad_all(face_box_, 0, 0);
        lv_obj_align(face_box_, LV_ALIGN_CENTER, 0, face_offset_y_);

        // MẮT TRÁI (Cyan)
        eye_left_ = lv_obj_create(face_box_);
        lv_obj_set_size(eye_left_, eye_w_, eye_h_);
        lv_obj_set_style_bg_color(eye_left_, color_cyan_, 0);
        lv_obj_set_style_bg_opa(eye_left_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_left_, eye_w_ / 2, 0);
        lv_obj_set_style_border_width(eye_left_, 0, 0);
        lv_obj_align(eye_left_, LV_ALIGN_CENTER, -eye_dist_ / 2, -4);

        highlight_left_ = lv_obj_create(eye_left_);
        lv_obj_set_size(highlight_left_, hl_size_, hl_size_);
        lv_obj_set_style_bg_color(highlight_left_, color_white_, 0);
        lv_obj_set_style_bg_opa(highlight_left_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(highlight_left_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(highlight_left_, 0, 0);
        lv_obj_align(highlight_left_, LV_ALIGN_TOP_RIGHT, -1, 1);

        // MẮT PHẢI (Cyan)
        eye_right_ = lv_obj_create(face_box_);
        lv_obj_set_size(eye_right_, eye_w_, eye_h_);
        lv_obj_set_style_bg_color(eye_right_, color_cyan_, 0);
        lv_obj_set_style_bg_opa(eye_right_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_right_, eye_w_ / 2, 0);
        lv_obj_set_style_border_width(eye_right_, 0, 0);
        lv_obj_align(eye_right_, LV_ALIGN_CENTER, eye_dist_ / 2, -4);

        highlight_right_ = lv_obj_create(eye_right_);
        lv_obj_set_size(highlight_right_, hl_size_, hl_size_);
        lv_obj_set_style_bg_color(highlight_right_, color_white_, 0);
        lv_obj_set_style_bg_opa(highlight_right_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(highlight_right_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(highlight_right_, 0, 0);
        lv_obj_align(highlight_right_, LV_ALIGN_TOP_RIGHT, -1, 1);

        // MÁ HỒNG TRÁI (3 vạch gạch)
        blush_left_ = lv_obj_create(face_box_);
        lv_obj_set_size(blush_left_, blush_gap_ * 2 + 3, blush_h_);
        lv_obj_set_style_bg_opa(blush_left_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(blush_left_, 0, 0);
        lv_obj_set_style_pad_all(blush_left_, 0, 0);
        lv_obj_align(blush_left_, LV_ALIGN_CENTER, -eye_dist_ / 2, eye_h_ / 2 + 5);

        for (int i = 0; i < 3; i++) {
            lv_obj_t* dash = lv_obj_create(blush_left_);
            lv_obj_set_size(dash, 2, blush_h_);
            lv_obj_set_style_bg_color(dash, color_pink_, 0);
            lv_obj_set_style_bg_opa(dash, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(dash, 1, 0);
            lv_obj_set_style_border_width(dash, 0, 0);
            lv_obj_set_pos(dash, i * blush_gap_, 0);
        }

        // MÁ HỒNG PHẢI (3 vạch gạch)
        blush_right_ = lv_obj_create(face_box_);
        lv_obj_set_size(blush_right_, blush_gap_ * 2 + 3, blush_h_);
        lv_obj_set_style_bg_opa(blush_right_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(blush_right_, 0, 0);
        lv_obj_set_style_pad_all(blush_right_, 0, 0);
        lv_obj_align(blush_right_, LV_ALIGN_CENTER, eye_dist_ / 2, eye_h_ / 2 + 5);

        for (int i = 0; i < 3; i++) {
            lv_obj_t* dash = lv_obj_create(blush_right_);
            lv_obj_set_size(dash, 2, blush_h_);
            lv_obj_set_style_bg_color(dash, color_pink_, 0);
            lv_obj_set_style_bg_opa(dash, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(dash, 1, 0);
            lv_obj_set_style_border_width(dash, 0, 0);
            lv_obj_set_pos(dash, i * blush_gap_, 0);
        }

        // MIỆNG MÈO 'ω' (:3)
        mouth_box_ = lv_obj_create(face_box_);
        lv_obj_set_size(mouth_box_, mouth_w_ * 2 + 2, mouth_h_);
        lv_obj_set_style_bg_opa(mouth_box_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(mouth_box_, 0, 0);
        lv_obj_set_style_pad_all(mouth_box_, 0, 0);
        lv_obj_align(mouth_box_, LV_ALIGN_CENTER, 0, eye_h_ / 2 + 5);

        mouth_left_ = lv_arc_create(mouth_box_);
        lv_obj_set_size(mouth_left_, mouth_w_, mouth_h_);
        lv_arc_set_angles(mouth_left_, 0, 180);
        lv_arc_set_bg_angles(mouth_left_, 0, 180);
        lv_obj_set_style_arc_color(mouth_left_, color_white_, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(mouth_left_, color_white_, LV_PART_MAIN);
        lv_obj_set_style_arc_width(mouth_left_, 2, LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(mouth_left_, 2, LV_PART_MAIN);
        lv_obj_remove_style(mouth_left_, NULL, LV_PART_KNOB);
        lv_obj_align(mouth_left_, LV_ALIGN_LEFT_MID, 0, 0);

        mouth_right_ = lv_arc_create(mouth_box_);
        lv_obj_set_size(mouth_right_, mouth_w_, mouth_h_);
        lv_arc_set_angles(mouth_right_, 0, 180);
        lv_arc_set_bg_angles(mouth_right_, 0, 180);
        lv_obj_set_style_arc_color(mouth_right_, color_white_, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(mouth_right_, color_white_, LV_PART_MAIN);
        lv_obj_set_style_arc_width(mouth_right_, 2, LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(mouth_right_, 2, LV_PART_MAIN);
        lv_obj_remove_style(mouth_right_, NULL, LV_PART_KNOB);
        lv_obj_align(mouth_right_, LV_ALIGN_RIGHT_MID, 0, 0);

        // Nhãn phụ đề nằm ở dưới đáy màn hình
        if (chat_message_label_) {
            lv_obj_set_width(chat_message_label_, width_ * 0.95);
            lv_obj_align(chat_message_label_, LV_ALIGN_BOTTOM_MID, 0, -4);
            lv_obj_set_style_text_color(chat_message_label_, color_white_, 0);
        }

        // Bắt đầu timer chu kỳ ngẫu nhiên: chớp mắt & ngó qua lại cứ mỗi 2.8 giây
        idle_timer_ = lv_timer_create(IdleTimerCallback, 2800, this);
        ESP_LOGI(FACE_TAG, "Tank Robot Interactive Face with Blinking & Looking Around initialized on TFT");
    }

public:
    RobotT1FaceDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                       int width, int height, int offset_x, int offset_y,
                       bool mirror_x, bool mirror_y, bool swap_xy)
        : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy) {
        SetupTankFaceUI();
        SetEmotion("neutral");
    }

    virtual ~RobotT1FaceDisplay() {
        if (idle_timer_) {
            lv_timer_delete(idle_timer_);
            idle_timer_ = nullptr;
        }
    }

    virtual void SetMediaOverlayActive(bool active) override {
        {
            DisplayLockGuard lock(this);
            media_overlay_active_ = active;
            CancelEyeAnimations();
        }
        SpiLcdDisplay::SetMediaOverlayActive(active);
        if (!active) {
            SetEmotion("neutral");
        }
    }

    virtual void SetEmotion(const char* emotion) override {
        DisplayLockGuard lock(this);
        if (!face_box_) return;

        current_emotion_ = emotion ? emotion : "neutral";
        CancelEyeAnimations();

        // Khi chuyển đổi cảm xúc, luôn trả vị trí nhìn về chính giữa
        UpdateEyePositions(0, 0);

        if (current_emotion_ == "happy" || current_emotion_ == "laughing" || current_emotion_ == "funny" || current_emotion_ == "loving") {
            lv_obj_set_height(eye_left_, 8);
            lv_obj_set_height(eye_right_, 8);
            lv_obj_add_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 0, 180);
            lv_arc_set_angles(mouth_right_, 0, 180);
        } else if (current_emotion_ == "sad" || current_emotion_ == "crying") {
            lv_obj_set_height(eye_left_, eye_h_ * 0.7);
            lv_obj_set_height(eye_right_, eye_h_ * 0.7);
            lv_obj_remove_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 180, 360);
            lv_arc_set_angles(mouth_right_, 180, 360);
        } else if (current_emotion_ == "angry") {
            lv_obj_set_style_bg_color(eye_left_, lv_color_hex(0xFF3D00), 0);
            lv_obj_set_style_bg_color(eye_right_, lv_color_hex(0xFF3D00), 0);
            lv_obj_set_height(eye_left_, eye_h_ * 0.8);
            lv_obj_set_height(eye_right_, eye_h_ * 0.8);
            lv_obj_add_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
        } else if (current_emotion_ == "sleepy") {
            lv_obj_set_height(eye_left_, 2);
            lv_obj_set_height(eye_right_, 2);
            lv_obj_add_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
        } else if (current_emotion_ == "surprised" || current_emotion_ == "shocked") {
            lv_obj_set_height(eye_left_, eye_h_ + 4);
            lv_obj_set_height(eye_right_, eye_h_ + 4);
            lv_obj_remove_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
        } else {
            // MẶC ĐỊNH CHUẨN: Mắt to tròn Cyan, đốm sáng trắng, má hồng 3 vạch, miệng mèo 'ω'
            lv_obj_set_style_bg_color(eye_left_, color_cyan_, 0);
            lv_obj_set_style_bg_color(eye_right_, color_cyan_, 0);
            lv_obj_set_height(eye_left_, eye_h_);
            lv_obj_set_height(eye_right_, eye_h_);
            lv_obj_remove_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 0, 180);
            lv_arc_set_angles(mouth_right_, 0, 180);
        }
    }
};

/**
 * @brief Bộ hiển thị biểu cảm Robot Tank Xiaozhi T1 cho Màn hình OLED (128x64 I2C)
 */
class RobotT1OledFaceDisplay : public OledDisplay {
private:
    lv_obj_t* face_box_ = nullptr;
    lv_obj_t* eye_left_ = nullptr;
    lv_obj_t* highlight_left_ = nullptr;
    lv_obj_t* eye_right_ = nullptr;
    lv_obj_t* highlight_right_ = nullptr;
    lv_obj_t* blush_left_ = nullptr;
    lv_obj_t* blush_right_ = nullptr;
    lv_obj_t* mouth_box_ = nullptr;
    lv_obj_t* mouth_left_ = nullptr;
    lv_obj_t* mouth_right_ = nullptr;
    lv_timer_t* idle_timer_ = nullptr;
    std::string current_emotion_ = "neutral";
    bool media_overlay_active_ = false;

    void CancelEyeAnimations() {
        if (eye_left_) lv_anim_del(eye_left_, nullptr);
        if (eye_right_) lv_anim_del(eye_right_, nullptr);
        lv_anim_del(this, nullptr);
    }

    int eye_w_ = 18;
    int eye_h_ = 22;
    int eye_dist_ = 38;
    int hl_size_ = 4;
    int mouth_w_ = 6;
    int mouth_h_ = 5;
    int blush_h_ = 3;
    int blush_gap_ = 3;
    int glance_dist_ = 6;

    void UpdateEyePositions(int dx, int dy) {
        if (!eye_left_ || !eye_right_) return;
        lv_obj_align(eye_left_, LV_ALIGN_CENTER, -eye_dist_ / 2 + dx, -3 + dy);
        lv_obj_align(eye_right_, LV_ALIGN_CENTER, eye_dist_ / 2 + dx, -3 + dy);

        int hl_x = (dx > 0) ? 0 : (dx < 0 ? -2 : -1);
        if (highlight_left_) lv_obj_align(highlight_left_, LV_ALIGN_TOP_RIGHT, hl_x, 1);
        if (highlight_right_) lv_obj_align(highlight_right_, LV_ALIGN_TOP_RIGHT, hl_x, 1);
    }

    void TriggerBlink(bool is_double = false) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a1;
        lv_anim_init(&a1);
        lv_anim_set_var(&a1, eye_left_);
        lv_anim_set_values(&a1, eye_h_, 2);
        lv_anim_set_duration(&a1, 90);
        lv_anim_set_reverse_duration(&a1, 90);
        if (is_double) {
            lv_anim_set_repeat_count(&a1, 2);
            lv_anim_set_repeat_delay(&a1, 60);
        }
        lv_anim_set_exec_cb(&a1, [](void* var, int32_t v) {
            lv_obj_set_height((lv_obj_t*)var, v);
        });
        lv_anim_start(&a1);

        lv_anim_t a2;
        lv_anim_init(&a2);
        lv_anim_set_var(&a2, eye_right_);
        lv_anim_set_values(&a2, eye_h_, 2);
        lv_anim_set_duration(&a2, 90);
        lv_anim_set_reverse_duration(&a2, 90);
        if (is_double) {
            lv_anim_set_repeat_count(&a2, 2);
            lv_anim_set_repeat_delay(&a2, 60);
        }
        lv_anim_set_exec_cb(&a2, [](void* var, int32_t v) {
            lv_obj_set_height((lv_obj_t*)var, v);
        });
        lv_anim_start(&a2);
    }

    void GlanceLeft(int distance = 7, uint32_t hold_ms = 800) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, this);
        lv_anim_set_values(&a, 0, -distance);
        lv_anim_set_duration(&a, 180);
        lv_anim_set_reverse_delay(&a, hold_ms);
        lv_anim_set_reverse_duration(&a, 180);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
        lv_anim_set_exec_cb(&a, [](void* var, int32_t val) {
            auto* self = static_cast<RobotT1OledFaceDisplay*>(var);
            self->UpdateEyePositions(val, 0);
        });
        lv_anim_start(&a);
    }

    void GlanceRight(int distance = 7, uint32_t hold_ms = 800) {
        if (!eye_left_ || !eye_right_) return;

        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, this);
        lv_anim_set_values(&a, 0, distance);
        lv_anim_set_duration(&a, 180);
        lv_anim_set_reverse_delay(&a, hold_ms);
        lv_anim_set_reverse_duration(&a, 180);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
        lv_anim_set_exec_cb(&a, [](void* var, int32_t val) {
            auto* self = static_cast<RobotT1OledFaceDisplay*>(var);
            self->UpdateEyePositions(val, 0);
        });
        lv_anim_start(&a);
    }

    static void IdleTimerCallback(lv_timer_t* timer) {
        auto* self = static_cast<RobotT1OledFaceDisplay*>(lv_timer_get_user_data(timer));
        if (!self || !self->face_box_ || self->media_overlay_active_) return;

        if (self->current_emotion_ == "neutral" || self->current_emotion_ == "idle") {
            uint32_t r = esp_random() % 100;
            if (r < 35) {
                self->TriggerBlink(false);
            } else if (r < 50) {
                self->TriggerBlink(true);
            } else if (r < 75) {
                self->GlanceLeft(self->glance_dist_, 750 + (esp_random() % 300));
            } else {
                self->GlanceRight(self->glance_dist_, 750 + (esp_random() % 300));
            }
        }
    }

    void SetupTankOledFaceUI() {
        DisplayLockGuard lock(this);

        // Trong OledDisplay (LV_COLOR_FORMAT_I1 + esp_lvgl_port):
        // lv_color_black() = BẬT pixel (SÁNG), lv_color_white() = TẮT pixel (TỐI).
        const lv_color_t oled_on = lv_color_black();
        const lv_color_t oled_off = lv_color_white();

        if (emotion_label_) lv_obj_add_flag(emotion_label_, LV_OBJ_FLAG_HIDDEN);
        if (content_left_) lv_obj_add_flag(content_left_, LV_OBJ_FLAG_HIDDEN);

        // Đưa khung chữ hội thoại xuống dải dưới cùng (cao 13px) để không che mắt
        if (content_right_ && chat_message_label_) {
            lv_obj_add_flag(content_right_, LV_OBJ_FLAG_IGNORE_LAYOUT);
            lv_obj_set_size(content_right_, width_, 13);
            lv_obj_align(content_right_, LV_ALIGN_BOTTOM_MID, 0, 0);
            lv_obj_set_style_bg_opa(content_right_, LV_OPA_TRANSP, 0);
            lv_obj_set_style_pad_all(content_right_, 0, 0);
            lv_obj_set_width(chat_message_label_, width_ - 4);
            lv_obj_set_style_pad_top(chat_message_label_, 0, 0);
            lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_CENTER, 0);
        }

        face_box_ = lv_obj_create(content_);
        lv_obj_add_flag(face_box_, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_clear_flag(face_box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scrollbar_mode(face_box_, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_size(face_box_, width_, 36);
        lv_obj_set_style_bg_opa(face_box_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(face_box_, 0, 0);
        lv_obj_set_style_pad_all(face_box_, 0, 0);
        lv_obj_align(face_box_, LV_ALIGN_TOP_MID, 0, 0);

        eye_left_ = lv_obj_create(face_box_);
        lv_obj_clear_flag(eye_left_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(eye_left_, eye_w_, eye_h_);
        lv_obj_set_style_bg_color(eye_left_, oled_on, 0);
        lv_obj_set_style_bg_opa(eye_left_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_left_, eye_w_ / 2, 0);
        lv_obj_set_style_border_width(eye_left_, 0, 0);
        lv_obj_set_style_pad_all(eye_left_, 0, 0);
        lv_obj_align(eye_left_, LV_ALIGN_CENTER, -eye_dist_ / 2, -3);

        highlight_left_ = lv_obj_create(eye_left_);
        lv_obj_clear_flag(highlight_left_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(highlight_left_, hl_size_, hl_size_);
        lv_obj_set_style_bg_color(highlight_left_, oled_off, 0);
        lv_obj_set_style_bg_opa(highlight_left_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(highlight_left_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(highlight_left_, 0, 0);
        lv_obj_align(highlight_left_, LV_ALIGN_TOP_RIGHT, -1, 1);

        eye_right_ = lv_obj_create(face_box_);
        lv_obj_clear_flag(eye_right_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(eye_right_, eye_w_, eye_h_);
        lv_obj_set_style_bg_color(eye_right_, oled_on, 0);
        lv_obj_set_style_bg_opa(eye_right_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_right_, eye_w_ / 2, 0);
        lv_obj_set_style_border_width(eye_right_, 0, 0);
        lv_obj_set_style_pad_all(eye_right_, 0, 0);
        lv_obj_align(eye_right_, LV_ALIGN_CENTER, eye_dist_ / 2, -3);

        highlight_right_ = lv_obj_create(eye_right_);
        lv_obj_clear_flag(highlight_right_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(highlight_right_, hl_size_, hl_size_);
        lv_obj_set_style_bg_color(highlight_right_, oled_off, 0);
        lv_obj_set_style_bg_opa(highlight_right_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(highlight_right_, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(highlight_right_, 0, 0);
        lv_obj_align(highlight_right_, LV_ALIGN_TOP_RIGHT, -1, 1);

        blush_left_ = lv_obj_create(face_box_);
        lv_obj_clear_flag(blush_left_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(blush_left_, blush_gap_ * 2 + 2, blush_h_);
        lv_obj_set_style_bg_opa(blush_left_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(blush_left_, 0, 0);
        lv_obj_set_style_pad_all(blush_left_, 0, 0);
        lv_obj_align(blush_left_, LV_ALIGN_CENTER, -eye_dist_ / 2, eye_h_ / 2 + 2);

        for (int i = 0; i < 3; i++) {
            lv_obj_t* dash = lv_obj_create(blush_left_);
            lv_obj_set_size(dash, 1, blush_h_);
            lv_obj_set_style_bg_color(dash, oled_on, 0);
            lv_obj_set_style_bg_opa(dash, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(dash, 0, 0);
            lv_obj_set_style_border_width(dash, 0, 0);
            lv_obj_set_pos(dash, i * blush_gap_, 0);
        }

        blush_right_ = lv_obj_create(face_box_);
        lv_obj_clear_flag(blush_right_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(blush_right_, blush_gap_ * 2 + 2, blush_h_);
        lv_obj_set_style_bg_opa(blush_right_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(blush_right_, 0, 0);
        lv_obj_set_style_pad_all(blush_right_, 0, 0);
        lv_obj_align(blush_right_, LV_ALIGN_CENTER, eye_dist_ / 2, eye_h_ / 2 + 2);

        for (int i = 0; i < 3; i++) {
            lv_obj_t* dash = lv_obj_create(blush_right_);
            lv_obj_set_size(dash, 1, blush_h_);
            lv_obj_set_style_bg_color(dash, oled_on, 0);
            lv_obj_set_style_bg_opa(dash, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(dash, 0, 0);
            lv_obj_set_style_border_width(dash, 0, 0);
            lv_obj_set_pos(dash, i * blush_gap_, 0);
        }

        mouth_box_ = lv_obj_create(face_box_);
        lv_obj_clear_flag(mouth_box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(mouth_box_, mouth_w_ * 2 + 2, mouth_h_);
        lv_obj_set_style_bg_opa(mouth_box_, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(mouth_box_, 0, 0);
        lv_obj_set_style_pad_all(mouth_box_, 0, 0);
        lv_obj_align(mouth_box_, LV_ALIGN_CENTER, 0, eye_h_ / 2 + 2);

        mouth_left_ = lv_arc_create(mouth_box_);
        lv_obj_set_size(mouth_left_, mouth_w_, mouth_h_);
        lv_arc_set_angles(mouth_left_, 0, 180);
        lv_arc_set_bg_angles(mouth_left_, 0, 180);
        lv_obj_set_style_arc_color(mouth_left_, oled_on, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(mouth_left_, oled_on, LV_PART_MAIN);
        lv_obj_set_style_arc_width(mouth_left_, 1, LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(mouth_left_, 1, LV_PART_MAIN);
        lv_obj_remove_style(mouth_left_, NULL, LV_PART_KNOB);
        lv_obj_align(mouth_left_, LV_ALIGN_LEFT_MID, 0, 0);

        mouth_right_ = lv_arc_create(mouth_box_);
        lv_obj_set_size(mouth_right_, mouth_w_, mouth_h_);
        lv_arc_set_angles(mouth_right_, 0, 180);
        lv_arc_set_bg_angles(mouth_right_, 0, 180);
        lv_obj_set_style_arc_color(mouth_right_, oled_on, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(mouth_right_, oled_on, LV_PART_MAIN);
        lv_obj_set_style_arc_width(mouth_right_, 1, LV_PART_INDICATOR);
        lv_obj_set_style_arc_width(mouth_right_, 1, LV_PART_MAIN);
        lv_obj_remove_style(mouth_right_, NULL, LV_PART_KNOB);
        lv_obj_align(mouth_right_, LV_ALIGN_RIGHT_MID, 0, 0);

        idle_timer_ = lv_timer_create(IdleTimerCallback, 2800, this);
        ESP_LOGI(FACE_TAG, "Tank Robot Interactive Face with Blinking & Looking Around initialized on OLED");
    }

public:
    RobotT1OledFaceDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                           int width, int height, bool mirror_x, bool mirror_y)
        : OledDisplay(panel_io, panel, width, height, mirror_x, mirror_y) {
        SetupTankOledFaceUI();
        SetEmotion("neutral");
    }

    virtual ~RobotT1OledFaceDisplay() {
        if (idle_timer_) {
            lv_timer_delete(idle_timer_);
            idle_timer_ = nullptr;
        }
    }

    virtual void SetMediaOverlayActive(bool active) override {
        {
            DisplayLockGuard lock(this);
            media_overlay_active_ = active;
            CancelEyeAnimations();
        }
        OledDisplay::SetMediaOverlayActive(active);
        if (!active) {
            SetEmotion("neutral");
        }
    }

    virtual void SetEmotion(const char* emotion) override {
        DisplayLockGuard lock(this);
        if (!face_box_) return;

        current_emotion_ = emotion ? emotion : "neutral";
        CancelEyeAnimations();
        UpdateEyePositions(0, 0);

        if (current_emotion_ == "happy" || current_emotion_ == "laughing" || current_emotion_ == "funny" || current_emotion_ == "loving") {
            lv_obj_set_height(eye_left_, 4);
            lv_obj_set_height(eye_right_, 4);
            lv_obj_add_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 0, 180);
            lv_arc_set_angles(mouth_right_, 0, 180);
        } else if (current_emotion_ == "sad" || current_emotion_ == "crying") {
            lv_obj_set_height(eye_left_, eye_h_ * 0.7);
            lv_obj_set_height(eye_right_, eye_h_ * 0.7);
            lv_obj_remove_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 180, 360);
            lv_arc_set_angles(mouth_right_, 180, 360);
        } else if (current_emotion_ == "sleepy") {
            lv_obj_set_height(eye_left_, 2);
            lv_obj_set_height(eye_right_, 2);
            lv_obj_add_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 0, 180);
            lv_arc_set_angles(mouth_right_, 0, 180);
        } else {
            // Mặc định & relaxed
            lv_obj_set_height(eye_left_, eye_h_);
            lv_obj_set_height(eye_right_, eye_h_);
            lv_obj_remove_flag(highlight_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(highlight_right_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_left_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(blush_right_, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_angles(mouth_left_, 0, 180);
            lv_arc_set_angles(mouth_right_, 0, 180);
        }
    }
};

#endif // __ROBOT_T1_FACE_DISPLAY_H__
