#include "boot_ui.h"
#include "boot_ui_internal.h"
#include "boot_ui_font.h"

#include <string.h>

#define COLOR_BACKGROUND 0x0b0e12U
#define COLOR_PANEL 0x13181dU
#define COLOR_TEXT 0xf1f0e9U
#define COLOR_MUTED 0x7f8b8dU
#define COLOR_DIM 0x78878aU
#define COLOR_TRACK 0x25302fU
#define COLOR_ACCENT 0x9be7c4U
#define COLOR_ERROR 0xff958dU

static uint32_t g_last_track_x = 0;
static uint32_t g_last_track_y = 0;
static uint32_t g_last_track_w = 0;
static uint32_t g_last_track_h = 0;

void boot_ui_get_last_track_rect(uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) {
  if (x != NULL) *x = g_last_track_x;
  if (y != NULL) *y = g_last_track_y;
  if (w != NULL) *w = g_last_track_w;
  if (h != NULL) *h = g_last_track_h;
}

typedef struct {
  char *data;
  size_t capacity;
  size_t length;
} text_builder;

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }
static uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }

static const char *nonempty(const char *text, const char *fallback) {
  return text != NULL && text[0] != '\0' ? text : fallback;
}

static int validate(const boot_ui_framebuffer *fb, const boot_ui_plan *plan,
                    const boot_ui_state *state, const char *const *logs,
                    size_t log_count) {
  size_t minimum;
  if (fb == NULL || plan == NULL || state == NULL || fb->pixels == NULL ||
      fb->width == 0 || fb->height == 0 || fb->width > UINT32_MAX / 4U ||
      fb->stride < fb->width * 4U ||
      (log_count != 0 && logs == NULL) ||
      state->status < BOOT_UI_STATUS_ACTIVE || state->status > BOOT_UI_STATUS_ERROR) {
    return BOOT_UI_ERROR_INVALID_ARGUMENT;
  }
  if (fb->format != BOOT_UI_PIXEL_BGRX8888 && fb->format != BOOT_UI_PIXEL_RGBX8888 &&
      fb->format != BOOT_UI_PIXEL_BGRA8888 && fb->format != BOOT_UI_PIXEL_RGBA8888) {
    return BOOT_UI_ERROR_UNSUPPORTED_FORMAT;
  }
  if (plan->stages == NULL || plan->stage_count == 0) {
    return BOOT_UI_ERROR_NO_STAGES;
  }
  if (state->current_stage >= plan->stage_count) {
    return BOOT_UI_ERROR_STAGE_OUT_OF_RANGE;
  }
  if (fb->height > SIZE_MAX / fb->stride) {
    return BOOT_UI_ERROR_BUFFER_TOO_SMALL;
  }
  minimum = (size_t)fb->height * fb->stride;
  return fb->size < minimum ? BOOT_UI_ERROR_BUFFER_TOO_SMALL : BOOT_UI_OK;
}

static uint32_t pack_pixel(uint32_t format, uint32_t color) {
  uint32_t r = (color >> 16) & 0xffU;
  uint32_t g = (color >> 8) & 0xffU;
  uint32_t b = color & 0xffU;
  switch (format) {
    case BOOT_UI_PIXEL_BGRX8888:
      return b | (g << 8) | (r << 16);
    case BOOT_UI_PIXEL_RGBX8888:
      return r | (g << 8) | (b << 16);
    case BOOT_UI_PIXEL_BGRA8888:
      return b | (g << 8) | (r << 16) | 0xff000000U;
    case BOOT_UI_PIXEL_RGBA8888:
      return r | (g << 8) | (b << 16) | 0xff000000U;
    default:
      return 0U;
  }
}

static void put_pixel(const boot_ui_framebuffer *fb, uint32_t x, uint32_t y,
                      uint32_t color) {
  uint8_t *p;
  if (x >= fb->width || y >= fb->height) return;
  p = fb->pixels + (size_t)y * fb->stride + (size_t)x * 4U;
  *(uint32_t *)p = pack_pixel(fb->format, color);
}

static void fill_rect(const boot_ui_framebuffer *fb, int32_t x, int32_t y,
                      uint32_t width, uint32_t height, uint32_t color) {
  int64_t left = x < 0 ? 0 : x;
  int64_t top = y < 0 ? 0 : y;
  int64_t right = (int64_t)x + width;
  int64_t bottom = (int64_t)y + height;
  uint32_t packed;
  uint32_t row;
  if (right > fb->width) right = fb->width;
  if (bottom > fb->height) bottom = fb->height;
  if (left >= right || top >= bottom || left >= fb->width || top >= fb->height) return;
  packed = pack_pixel(fb->format, color);
  for (row = (uint32_t)top; row < (uint32_t)bottom; ++row) {
    uint32_t *dst = (uint32_t *)(fb->pixels + (size_t)row * fb->stride) + (uint32_t)left;
    uint32_t cols = (uint32_t)(right - left);
    uint32_t col;
    for (col = 0; col < cols; ++col) {
      dst[col] = packed;
    }
  }
}

static void draw_text(const boot_ui_framebuffer *fb, const char *text,
                      int32_t x, int32_t y, uint32_t scale, uint32_t color) {
  size_t index;
  if (text == NULL || scale == 0) return;
  for (index = 0; text[index] != '\0'; ++index) {
    uint32_t code = (uint8_t)text[index];
    uint32_t row;
    if (code < 32 || code > 126) code = '?';
    for (row = 0; row < BOOT_UI_CELL_H; ++row) {
      uint32_t bits = g_boot_ui_font[code - 32][row];
      uint32_t column;
      for (column = 0; column < BOOT_UI_CELL_W; ++column) {
        uint32_t dy;
        if ((bits & (1U << column)) == 0) continue;
        for (dy = 0; dy < scale; ++dy) {
          uint32_t dx;
          for (dx = 0; dx < scale; ++dx) {
            int64_t px = (int64_t)x + (int64_t)(index * BOOT_UI_CELL_W + column) * scale + dx;
            int64_t py = (int64_t)y + (int64_t)row * scale + dy;
            if (px >= 0 && py >= 0 && px < fb->width && py < fb->height) {
              put_pixel(fb, (uint32_t)px, (uint32_t)py, color);
            }
          }
        }
      }
    }
  }
}

static size_t text_capacity(uint32_t max_width, uint32_t scale) {
  if (scale == 0 || max_width < BOOT_UI_CELL_W * scale) return 0;
  return max_width / (BOOT_UI_CELL_W * scale);
}

static void draw_fitted(const boot_ui_framebuffer *fb, const char *text,
                        int32_t x, int32_t y, uint32_t max_width,
                        uint32_t scale, uint32_t color, int right_aligned) {
  char buffer[192];
  size_t length;
  size_t capacity;
  size_t copy;
  int32_t start = x;
  if (text == NULL || scale == 0) return;
  length = strlen(text);
  capacity = text_capacity(max_width, scale);
  if (capacity == 0) return;
  if (length > capacity) {
    if (capacity >= sizeof(buffer)) capacity = sizeof(buffer) - 1;
    copy = capacity > 3 ? capacity - 3 : capacity;
    memcpy(buffer, text, copy);
    if (capacity > 3) memcpy(buffer + copy, "...", 3);
    buffer[capacity] = '\0';
    text = buffer;
    length = capacity;
  }
  if (right_aligned && length * BOOT_UI_CELL_W * scale < max_width) {
    start += (int32_t)(max_width - length * BOOT_UI_CELL_W * scale);
  }
  draw_text(fb, text, start, y, scale, color);
}

static uint32_t draw_wrapped(const boot_ui_framebuffer *fb, const char *text,
                             int32_t x, int32_t y, uint32_t max_width,
                             uint32_t scale, uint32_t max_lines, uint32_t color) {
  size_t offset = 0;
  uint32_t line = 0;
  size_t capacity;
  size_t length;
  if (text == NULL || scale == 0 || max_lines == 0) return (uint32_t)y;
  capacity = text_capacity(max_width, scale);
  if (capacity == 0) return (uint32_t)y;
  length = strlen(text);
  while (offset < length && line < max_lines) {
    size_t remaining = length - offset;
    size_t take = remaining < capacity ? remaining : capacity;
    char buffer[192];
    if (line + 1 == max_lines && remaining > capacity) {
      draw_fitted(fb, text + offset, x, y, max_width, scale, color, 0);
      return (uint32_t)y + BOOT_UI_CELL_H * scale;
    }
    if (take == capacity && offset + take < length) {
      size_t cut = take;
      while (cut > take / 2 && text[offset + cut] != ' ') --cut;
      if (text[offset + cut] == ' ') take = cut;
    }
    if (take >= sizeof(buffer)) take = sizeof(buffer) - 1;
    memcpy(buffer, text + offset, take);
    buffer[take] = '\0';
    draw_text(fb, buffer, x, y, scale, color);
    ++line;
    y += (int32_t)(BOOT_UI_CELL_H * scale);
    offset += take;
    while (text[offset] == ' ') ++offset;
  }
  return (uint32_t)y;
}

static void builder_append(text_builder *builder, const char *text) {
  if (text == NULL) return;
  while (*text != '\0' && builder->length + 1 < builder->capacity) {
    builder->data[builder->length++] = *text++;
  }
  builder->data[builder->length] = '\0';
}

static void builder_uint(text_builder *builder, size_t value) {
  char digits[24];
  size_t count = 0;
  if (value == 0) {
    builder_append(builder, "0");
    return;
  }
  while (value != 0 && count < sizeof(digits)) {
    digits[count++] = (char)('0' + value % 10);
    value /= 10;
  }
  while (count != 0) {
    char one[2] = { digits[--count], '\0' };
    builder_append(builder, one);
  }
}

static uint32_t base_scale(const boot_ui_framebuffer *fb) {
  uint32_t dimension = min_u32(fb->width, fb->height);
  uint32_t scale = dimension / 360U;
  if (scale < 1) scale = 1;
  if (scale > 6) scale = 6;
  return scale;
}

static uint32_t progress_value(const boot_ui_plan *plan, const boot_ui_state *state) {
  if (state->status == BOOT_UI_STATUS_COMPLETE) return 1000;
  if (state->progress_permille != BOOT_UI_PROGRESS_FROM_STAGE) {
    return min_u32(state->progress_permille, 1000);
  }
  return (uint32_t)((state->current_stage + 1) * 1000 / plan->stage_count);
}

static void draw_header(const boot_ui_framebuffer *fb, const boot_ui_plan *plan,
                        uint32_t margin, uint32_t scale) {
  uint32_t inner = fb->width - 2 * margin;
  int32_t y = (int32_t)(fb->height * 7 / 100);
  uint32_t left = inner * 58 / 100;
  draw_fitted(fb, nonempty(plan->product_name, "BOOT UI"), (int32_t)margin, y,
              left, scale, COLOR_TEXT, 0);
  draw_fitted(fb, nonempty(plan->environment, "FIRMWARE"), (int32_t)(margin + left), y,
              inner - left, scale, COLOR_MUTED, 1);
}

static uint32_t footer_lines(const boot_ui_framebuffer *fb, uint32_t margin) {
  uint32_t inner = fb->width - 2 * margin;
  return inner >= 560 && inner < 1300 ? 3 : 2;
}

static void draw_footer(const boot_ui_framebuffer *fb, const boot_ui_plan *plan,
                        const boot_ui_state *state, uint32_t margin,
                        uint32_t scale, uint32_t y) {
  uint32_t inner = fb->width - 2 * margin;
  uint32_t half = inner / 2;
  uint32_t step = BOOT_UI_CELL_H * scale + 5;
  uint32_t medium = inner >= 560 && inner < 1300;
  char left[192];
  char right[192];
  text_builder a = { left, sizeof(left), 0 };
  text_builder b = { right, sizeof(right), 0 };
  left[0] = '\0';
  right[0] = '\0';
  builder_append(&a, "MU ");
  builder_append(&a, nonempty(state->firmware_version, "-"));
  builder_append(&a, " / DARWINBOOT ");
  builder_append(&a, nonempty(state->darwinboot_version, "-"));
  builder_append(&b, "XNU ");
  builder_append(&b, nonempty(state->xnu_version, "-"));
  draw_fitted(fb, left, (int32_t)margin, (int32_t)y,
              medium ? inner : half, scale, COLOR_DIM, 0);
  if (!medium) {
    draw_fitted(fb, right, (int32_t)(margin + half), (int32_t)y,
                inner - half, scale, COLOR_DIM, 1);
  }
  left[0] = '\0';
  a.length = 0;
  if (!medium) {
    right[0] = '\0';
    b.length = 0;
  }
  builder_append(&a, "PAYLOAD ");
  builder_append(&a, nonempty(state->payload_version, "-"));
  if (medium) {
    builder_append(&b, " / PAYLOAD ");
    builder_append(&b, nonempty(state->payload_version, "-"));
    draw_fitted(fb, right, (int32_t)margin, (int32_t)(y + step), inner, scale, COLOR_DIM, 0);
    draw_fitted(fb, nonempty(plan->device_name, "UNKNOWN DEVICE"),
                (int32_t)margin, (int32_t)(y + 2 * step), inner, scale, COLOR_DIM, 1);
  } else {
    builder_append(&b, nonempty(plan->device_name, "UNKNOWN DEVICE"));
    draw_fitted(fb, left, (int32_t)margin, (int32_t)(y + step), half, scale, COLOR_DIM, 0);
    draw_fitted(fb, right, (int32_t)(margin + half), (int32_t)(y + step),
                inner - half, scale, COLOR_DIM, 1);
  }
}

static void draw_stage_labels(const boot_ui_framebuffer *fb,
                              const boot_ui_plan *plan,
                              const boot_ui_state *state,
                              uint32_t margin, uint32_t y, uint32_t scale) {
  uint32_t inner = fb->width - 2 * margin;
  if (plan->stage_count <= 4 && inner >= 480) {
    size_t index;
    uint32_t slot = inner / plan->stage_count;
    for (index = 0; index < plan->stage_count; ++index) {
      uint32_t color = index <= state->current_stage ? COLOR_ACCENT : COLOR_MUTED;
      if (state->status == BOOT_UI_STATUS_ERROR && index == state->current_stage) color = COLOR_ERROR;
      draw_fitted(fb, nonempty(plan->stages[index].name, "STAGE"),
                  (int32_t)(margin + index * slot), (int32_t)y,
                  slot > 4 ? slot - 4 : 0, scale, color, 0);
    }
  } else {
    char counter[64];
    text_builder builder = { counter, sizeof(counter), 0 };
    counter[0] = '\0';
    draw_fitted(fb, nonempty(plan->stages[state->current_stage].name, "STAGE"),
                (int32_t)margin, (int32_t)y, inner / 2, scale,
                state->status == BOOT_UI_STATUS_ERROR ? COLOR_ERROR : COLOR_ACCENT, 0);
    if (inner >= 480) builder_append(&builder, "STAGE ");
    builder_uint(&builder, state->current_stage + 1);
    builder_append(&builder, " / ");
    builder_uint(&builder, plan->stage_count);
    draw_fitted(fb, counter, (int32_t)(margin + inner / 2), (int32_t)y,
                inner - inner / 2, scale, COLOR_MUTED, 1);
  }
}

int boot_ui_render_snapshot(const boot_ui_framebuffer *framebuffer,
                            const boot_ui_plan *plan,
                            const boot_ui_state *state,
                            const char *const *logs,
                            size_t log_count) {
  const boot_ui_framebuffer *fb = framebuffer;
  const boot_ui_stage *stage;
  const char *title;
  const char *detail;
  int result;
  uint32_t base;
  uint32_t small;
  uint32_t margin;
  uint32_t wide_margin;
  uint32_t wide_inner;
  uint32_t inner;
  uint32_t title_scale;
  uint32_t detail_scale;
  uint32_t hero_y;
  uint32_t next_y;
  uint32_t labels_y;
  uint32_t track_y;
  uint32_t track_height;
  uint32_t footer_y;
  uint32_t footer_height;
  uint32_t gap;
  uint32_t footer_gap;
  uint32_t accent;
  uint32_t progress;
  int error;
  int messages_drawn = 0;
  result = validate(fb, plan, state, logs, log_count);
  if (result != BOOT_UI_OK) return result;
  error = state->status == BOOT_UI_STATUS_ERROR;
  stage = &plan->stages[state->current_stage];
  title = error ? nonempty(state->error_title, "Boot stopped") : nonempty(stage->title, stage->name);
  detail = error ? nonempty(state->error_detail, "The boot chain reported an error.") : stage->detail;
  accent = error ? COLOR_ERROR : COLOR_ACCENT;
  base = base_scale(fb);
  small = max_u32(1, base / 2);
  margin = max_u32(8, min_u32(fb->width, fb->height) * 4 / 100);
  margin = min_u32(margin, fb->width / 4);
  margin = min_u32(margin, fb->height / 8);
  inner = fb->width - 2 * margin;
  wide_margin = margin;
  wide_inner = inner;
  gap = max_u32(6, small * 8);
  footer_gap = max_u32(32, margin / 2);
  title_scale = max_u32(1, (base * 3 + 3) / 4);
  detail_scale = max_u32(1, base / 2);
  progress = progress_value(plan, state);
  fill_rect(fb, 0, 0, fb->width, fb->height, COLOR_BACKGROUND);
  draw_header(fb, plan, margin, small);
  hero_y = fb->height * (fb->width > fb->height ? 20 : 26) / 100;
  if (error) {
    uint32_t mark = BOOT_UI_CELL_H * title_scale;
    fill_rect(fb, (int32_t)margin, (int32_t)hero_y, mark / 8 + 1, mark, COLOR_ERROR);
    title_scale = max_u32(1, title_scale - 1);
  }
  title = nonempty(title, "Stage");
  while (title_scale > 1 && strlen(title) * BOOT_UI_CELL_W * title_scale > inner) --title_scale;
  draw_fitted(fb, title, (int32_t)margin, (int32_t)hero_y, inner, title_scale, accent, 0);
  next_y = hero_y + BOOT_UI_CELL_H * title_scale + gap;
  next_y = draw_wrapped(fb, detail, (int32_t)margin, (int32_t)next_y, inner,
                        detail_scale, 2, COLOR_MUTED);
  labels_y = fb->height * (fb->width > fb->height ? 50 : 49) / 100;
  if (labels_y < next_y + gap) labels_y = next_y + gap;
  draw_stage_labels(fb, plan, state, wide_margin, labels_y, small);
  track_y = labels_y + BOOT_UI_CELL_H * small + gap;
  track_height = max_u32(6, base * 2);
  g_last_track_x = wide_margin;
  g_last_track_y = track_y;
  g_last_track_w = wide_inner;
  g_last_track_h = track_height;
  fill_rect(fb, (int32_t)wide_margin, (int32_t)track_y, wide_inner, track_height, COLOR_TRACK);
  if (progress != 0) {
    fill_rect(fb, (int32_t)wide_margin, (int32_t)track_y,
              wide_inner * progress / 1000, track_height, accent);
  }
  footer_height = footer_lines(fb, margin) * BOOT_UI_CELL_H * small +
                  (footer_lines(fb, margin) - 1) * 5;
  footer_y = fb->height > margin + footer_height ?
             fb->height - margin - footer_height : fb->height;
  if (fb->height >= 700 && footer_y > track_y + track_height + gap + footer_gap) {
    uint32_t pad = max_u32(6, small * 6);
    uint32_t line_height = BOOT_UI_CELL_H * small;
    size_t available_logs = log_count < 3 ? log_count : 3;
    uint32_t rows = log_count != 0 ? (uint32_t)available_logs : 2;
    uint32_t panel_height = (rows + 1) * line_height + 2 * pad;
    uint32_t available = footer_y - track_y - track_height - gap - footer_gap;
    if (panel_height <= available) {
      uint32_t panel_y = footer_y - footer_gap - panel_height;
      uint32_t text_y = panel_y + pad;
      char counter[64];
      text_builder builder = { counter, sizeof(counter), 0 };
      counter[0] = '\0';
      messages_drawn = 1;
      fill_rect(fb, (int32_t)wide_margin, (int32_t)panel_y, wide_inner, panel_height, COLOR_PANEL);
      draw_fitted(fb, error ? "ERROR DETAIL" : log_count != 0 ? "FIRMWARE MESSAGES" : "CURRENT STATUS",
                  (int32_t)(wide_margin + pad), (int32_t)text_y,
                  wide_inner / 2 - pad, max_u32(1, small - 1), COLOR_MUTED, 0);
      builder_append(&builder, "STAGE ");
      builder_uint(&builder, state->current_stage + 1);
      builder_append(&builder, " / ");
      builder_uint(&builder, plan->stage_count);
      draw_fitted(fb, counter, (int32_t)(wide_margin + wide_inner / 2), (int32_t)text_y,
                  wide_inner / 2 - pad, max_u32(1, small - 1), COLOR_MUTED, 1);
      text_y += line_height;
      if (log_count != 0) {
        size_t first = log_count - rows;
        uint32_t index;
        for (index = 0; index < rows; ++index) {
          const char *message = nonempty(logs[first + index], "-");
          uint32_t color = index + 1 == rows ? (error ? COLOR_ERROR : COLOR_TEXT) : COLOR_MUTED;
          draw_fitted(fb, message, (int32_t)(wide_margin + pad), (int32_t)text_y,
                      wide_inner - 2 * pad, max_u32(1, small - 1), color, 0);
          text_y += line_height;
        }
      } else {
        const char *status_text;
        draw_fitted(fb, error ? nonempty(state->error_code, "Unknown error") : title,
                    (int32_t)(wide_margin + pad), (int32_t)text_y, wide_inner - 2 * pad,
                    small, error ? COLOR_ERROR : COLOR_TEXT, 0);
        text_y += line_height;
        status_text = error ? detail : nonempty(stage->status, detail);
        draw_fitted(fb, status_text, (int32_t)(wide_margin + pad), (int32_t)text_y,
                    wide_inner - 2 * pad, max_u32(1, small - 1), COLOR_MUTED, 0);
      }
    }
  }
  if (!messages_drawn && log_count != 0 && footer_y > track_y + track_height + 2 * gap) {
    const char *latest = nonempty(logs[log_count - 1], "-");
    draw_fitted(fb, latest, (int32_t)wide_margin,
                (int32_t)(track_y + track_height + gap), wide_inner,
                max_u32(1, small - 1), error ? COLOR_ERROR : COLOR_MUTED, 0);
  }
  draw_footer(fb, plan, state, margin, max_u32(1, small - 1), footer_y);
  return BOOT_UI_OK;
}

int boot_ui_render(const boot_ui_framebuffer *framebuffer,
                   const boot_ui_plan *plan,
                   const boot_ui_state *state) {
  return boot_ui_render_snapshot(framebuffer, plan, state, NULL, 0);
}

const char *boot_ui_result_string(int result) {
  switch (result) {
    case BOOT_UI_OK: return "ok";
    case BOOT_UI_ERROR_INVALID_ARGUMENT: return "invalid argument";
    case BOOT_UI_ERROR_BUFFER_TOO_SMALL: return "framebuffer too small";
    case BOOT_UI_ERROR_UNSUPPORTED_FORMAT: return "unsupported pixel format";
    case BOOT_UI_ERROR_NO_STAGES: return "stage plan is empty";
    case BOOT_UI_ERROR_STAGE_OUT_OF_RANGE: return "current stage is outside the plan";
    default: return "unknown error";
  }
}
