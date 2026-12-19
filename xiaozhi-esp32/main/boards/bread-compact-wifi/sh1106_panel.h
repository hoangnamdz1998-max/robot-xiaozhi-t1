#ifndef _SH1106_PANEL_H_
#define _SH1106_PANEL_H_

#include <cstdlib>
#include <cstring>
#include <esp_lcd_panel_interface.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_err.h>

typedef struct {
    esp_lcd_panel_t base;
    esp_lcd_panel_io_handle_t io;
    int x_offset;
    bool mirror_x;
    bool mirror_y;
} sh1106_panel_t;

static esp_err_t sh1106_del(esp_lcd_panel_t *panel) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    free(sh);
    return ESP_OK;
}

static esp_err_t sh1106_reset(esp_lcd_panel_t *panel) {
    return ESP_OK;
}

static esp_err_t sh1106_init(esp_lcd_panel_t *panel) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    const uint8_t cmds[] = {
        0xAE,       // Display OFF
        0xD5, 0x80, // Clock divide ratio
        0xA8, 0x3F, // Multiplex ratio 1/64
        0xD3, 0x00, // Display offset 0
        0x40,       // Start line 0
        0xAD, 0x8B, // DC-DC ON
        0xA1,       // Segment remap
        0xC8,       // COM scan dec
        0xDA, 0x12, // COM pins
        0x81, 0xCF, // Contrast
        0xD9, 0x1F, // Pre-charge
        0xDB, 0x40, // VCOMH
        0xA4,       // Entire display ON resume
        0xA6,       // Normal display
    };
    for (size_t i = 0; i < sizeof(cmds); i++) {
        esp_lcd_panel_io_tx_param(sh->io, cmds[i], nullptr, 0);
    }
    return ESP_OK;
}

static esp_err_t sh1106_disp_on_off(esp_lcd_panel_t *panel, bool on_off) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    return esp_lcd_panel_io_tx_param(sh->io, on_off ? 0xAF : 0xAE, nullptr, 0);
}

static esp_err_t sh1106_invert_color(esp_lcd_panel_t *panel, bool invert) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    return esp_lcd_panel_io_tx_param(sh->io, invert ? 0xA7 : 0xA6, nullptr, 0);
}

static esp_err_t sh1106_mirror(esp_lcd_panel_t *panel, bool mirror_x, bool mirror_y) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    esp_lcd_panel_io_tx_param(sh->io, mirror_x ? 0xA0 : 0xA1, nullptr, 0);
    esp_lcd_panel_io_tx_param(sh->io, mirror_y ? 0xC0 : 0xC8, nullptr, 0);
    return ESP_OK;
}

static esp_err_t sh1106_draw_bitmap(esp_lcd_panel_t *panel, int x_start, int y_start, int x_end, int y_end, const void *color_data) {
    sh1106_panel_t *sh = __containerof(panel, sh1106_panel_t, base);
    const uint8_t *buf = static_cast<const uint8_t *>(color_data);
    int w = x_end - x_start;
    int page_start = y_start / 8;
    int page_end = (y_end - 1) / 8;
    int col = x_start + sh->x_offset;

    for (int page = page_start; page <= page_end; page++) {
        esp_lcd_panel_io_tx_param(sh->io, 0xB0 | (page & 0x07), nullptr, 0);
        esp_lcd_panel_io_tx_param(sh->io, col & 0x0F, nullptr, 0);
        esp_lcd_panel_io_tx_param(sh->io, 0x10 | ((col >> 4) & 0x0F), nullptr, 0);
        esp_lcd_panel_io_tx_color(sh->io, -1, buf + (page - page_start) * w, w);
    }
    return ESP_OK;
}

static inline esp_err_t esp_lcd_new_panel_sh1106_custom(esp_lcd_panel_io_handle_t io, esp_lcd_panel_handle_t *ret_panel) {
    sh1106_panel_t *sh = static_cast<sh1106_panel_t *>(calloc(1, sizeof(sh1106_panel_t)));
    if (!sh) return ESP_ERR_NO_MEM;
    sh->io = io;
    sh->x_offset = 2; // SH1106 132x64 RAM -> 128x64 visible
    sh->base.del = sh1106_del;
    sh->base.reset = sh1106_reset;
    sh->base.init = sh1106_init;
    sh->base.draw_bitmap = sh1106_draw_bitmap;
    sh->base.invert_color = sh1106_invert_color;
    sh->base.mirror = sh1106_mirror;
    sh->base.disp_on_off = sh1106_disp_on_off;
    *ret_panel = &sh->base;
    return ESP_OK;
}

#endif // _SH1106_PANEL_H_
