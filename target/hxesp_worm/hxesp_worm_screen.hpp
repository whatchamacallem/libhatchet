#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

// The board's 240x240 ST7789 LCD on the card's SPI bus, showing text in X11's
// misc-fixed 8x13 font at twice its size. Level 1. A task draws each row whose
// text or colors changed, 20 times a second.

#include <hx/hxarray.hpp>

#include "esp_lcd_types.h"
#include "freertos/FreeRTOS.h"

constexpr hxsize_t c_hxesp_worm_screen_columns = 15;

constexpr hxsize_t c_hxesp_worm_screen_rows = 9;

// The pairs of screen pixels in a row of text, 240 / 2 by 26.
constexpr hxsize_t c_hxesp_worm_screen_strip_size = 3120;

class hxesp_worm_screen_cell {
public:
	hxattr_nodiscard bool operator==(const hxesp_worm_screen_cell& x_) const = default;

	// Below 128. Codes that are not printable show as '?'.
	char code;
	// Bits 4 to 6 are the background and bits 0 to 2 the foreground. In each,
	// bit 0 is red, bit 1 green and bit 2 blue at full intensity. Bits 3 and 7
	// are zero.
	uint8_t colors;
};

// Starts as white spaces on black. Must be static, as the panel takes the strips
// by DMA and the task is not ended.
class hxesp_worm_screen {
public:
	// `frame_function_` is called before each frame is drawn.
	explicit hxesp_worm_screen(void (*frame_function_)(hxesp_worm_screen& screen_));

	// Formats text that fits the rest of the row.
	void print(hxsize_t row_, hxsize_t column_, uint8_t colors_, const char* format_, ...)
		hxattr_printf(5, 6);

	// Called once on the main task after the card's SPI bus is initialized.
	hxattr_nodiscard bool start(void);

private:
	using row_t_ = hxarray<hxesp_worm_screen_cell, c_hxesp_worm_screen_columns>;

	hxesp_worm_screen(const hxesp_worm_screen&) = delete;
	void operator=(const hxesp_worm_screen&) = delete;

	esp_err_t update_(void);

	void (*m_frame_function_)(hxesp_worm_screen& screen_);
	esp_lcd_panel_handle_t m_panel_;
	hxarray<row_t_, c_hxesp_worm_screen_rows> m_rows_;

	// The rows last drawn.
	hxarray<row_t_, c_hxesp_worm_screen_rows> m_shown_rows_;

	// A row of text is filled into one strip while the panel takes the other.
	// Each draw returns once the draw before it is sent, so the strip filled
	// next is free.
	hxarray<hxarray<uint32_t, c_hxesp_worm_screen_strip_size>, 2> m_strips_;
	hxsize_t m_strip_index_;

	// Leaves the frame function room for vsnprintf.
	hxarray<StackType_t, 4096> m_stack_;
	StaticTask_t m_task_storage_;
};
