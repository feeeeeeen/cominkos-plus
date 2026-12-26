/**
 * @file test_screen.cc
 * @brief Bring-up test screen drawn directly into the EPDiy framebuffer.
 */

#include "test_screen.h"

#include "epd_logical.h"
#include "epdiy.h"
#include "metalio_epd.h"
#include "panel_power.h"

#include "canvas.h"

#include <cstdio>

#include <esp_log.h>
#include <esp_timer.h>

#define TAG "TestScreen"

namespace {

constexpr int kTemperatureC = 25; // Same fixed value as the vendor refresh path
constexpr int kMarkSize = 16;     // Touch mark edge, logical pixels

// Logical portrait rectangle -> native landscape rectangle.
EpdRect ToPhysical(int x, int y, int w, int h) {
    EpdRect rect;
    rect.x = y;
    rect.y = EPD_LOGICAL_W - x - w;
    rect.width = h;
    rect.height = w;
    return rect;
}

void FillLogical(uint8_t* fb, int x, int y, int w, int h, uint8_t color) {
    epd_fill_rect(ToPhysical(x, y, w, h), color, fb);
}

// 16 levels: 0x00 (black) .. 0xF0 (white); EPDiy uses the upper nibble.
uint8_t Gray(int level) {
    return static_cast<uint8_t>(level << 4);
}

bool Update(EpdiyHighlevelState* hl, EpdDrawMode mode, const EpdRect* area) {
    const int64_t start = esp_timer_get_time();
    PanelPower_On();
    const EpdDrawError err = area != nullptr ? epd_hl_update_area(hl, mode, kTemperatureC, *area)
                                             : epd_hl_update_screen(hl, mode, kTemperatureC);
    PanelPower_Used();
    const int ms = static_cast<int>((esp_timer_get_time() - start) / 1000);
    if (err != EPD_DRAW_SUCCESS) {
        ESP_LOGE(TAG, "update mode=%d failed err=0x%x (%d ms)", static_cast<int>(mode),
                 static_cast<unsigned>(err), ms);
        return false;
    }
    ESP_LOGI(TAG, "update mode=%d ok (%d ms)", static_cast<int>(mode), ms);
    return true;
}

} // namespace

bool TestScreen_DrawFull(void) {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    uint8_t* fb = epd_hl_get_framebuffer(hl);
    epd_hl_set_all_white(hl);

    const int w = EPD_LOGICAL_W;
    const int h = EPD_LOGICAL_H;

    // Frame: 4 px black border on the panel edge.
    FillLogical(fb, 0, 0, w, 4, Gray(0));
    FillLogical(fb, 0, h - 4, w, 4, Gray(0));
    FillLogical(fb, 0, 0, 4, h, Gray(0));
    FillLogical(fb, w - 4, 0, 4, h, Gray(0));

    // Top half: 16 horizontal bands, black (top) to white (bottom).
    const int band_top = 40;
    const int band_h = 32;
    for (int level = 0; level < 16; ++level) {
        FillLogical(fb, 40, band_top + level * band_h, w - 80, band_h, Gray(level));
    }

    // Bottom half: 4x4 grid of squares with the same 16 levels, outlined.
    const int grid_top = band_top + 16 * band_h + 40;
    const int cell = (w - 80) / 4;
    for (int level = 0; level < 16; ++level) {
        const int cx = 40 + (level % 4) * cell;
        const int cy = grid_top + (level / 4) * cell;
        FillLogical(fb, cx, cy, cell, cell, Gray(0));
        FillLogical(fb, cx + 2, cy + 2, cell - 4, cell - 4, Gray(level));
    }

    // Corner markers to check orientation: solid square at logical top-left.
    FillLogical(fb, 8, 8, 24, 24, Gray(0));

    // Labels: title in the top margin, level numbers on bands and squares
    // (black on light levels, white on dark ones).
    ui::Canvas canvas(fb, epd_width(), epd_height());
    canvas.DrawText(44, 5, "ComInkOS Plus テスト画面 16階調", 0);
    char label[8];
    for (int level = 0; level < 16; ++level) {
        const uint8_t ink = level < 8 ? 15 : 0;
        std::snprintf(label, sizeof(label), "%d", level);
        canvas.DrawTextIn({48, band_top + level * band_h, 80, band_h}, label, ink, ui::Align::Left);
        const int cx = 40 + (level % 4) * cell;
        const int cy = grid_top + (level / 4) * cell;
        canvas.DrawTextIn({cx, cy, cell, cell}, label, ink);
    }

    return Update(hl, MODE_GC16, nullptr);
}

bool TestScreen_DrawTouchMark(int x, int y) {
    if (!MetalioEpd_Ready()) return false;
    EpdiyHighlevelState* hl = MetalioEpd_Hl();
    uint8_t* fb = epd_hl_get_framebuffer(hl);

    int left = x - kMarkSize / 2;
    int top = y - kMarkSize / 2;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (left > EPD_LOGICAL_W - kMarkSize) left = EPD_LOGICAL_W - kMarkSize;
    if (top > EPD_LOGICAL_H - kMarkSize) top = EPD_LOGICAL_H - kMarkSize;

    FillLogical(fb, left, top, kMarkSize, kMarkSize, Gray(0));
    const EpdRect area = ToPhysical(left, top, kMarkSize, kMarkSize);
    return Update(hl, MODE_DU, &area);
}
