#ifndef BOOT_UI_H
#define BOOT_UI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOOT_UI_PROGRESS_FROM_STAGE UINT32_MAX
#define BOOT_UI_LOG_CAPACITY 8
#define BOOT_UI_LOG_MESSAGE_BYTES 192

typedef enum {
  BOOT_UI_PIXEL_BGRX8888 = 0,
  BOOT_UI_PIXEL_RGBX8888,
  BOOT_UI_PIXEL_BGRA8888,
  BOOT_UI_PIXEL_RGBA8888
} boot_ui_pixel_format;

typedef enum {
  BOOT_UI_STATUS_ACTIVE = 0,
  BOOT_UI_STATUS_COMPLETE,
  BOOT_UI_STATUS_ERROR
} boot_ui_status;

typedef struct {
  uint8_t *pixels;
  size_t size;
  uint32_t width;
  uint32_t height;
  uint32_t stride;
  boot_ui_pixel_format format;
} boot_ui_framebuffer;

typedef struct {
  const char *name;
  const char *title;
  const char *detail;
  const char *status;
} boot_ui_stage;

typedef struct {
  const boot_ui_stage *stages;
  size_t stage_count;
  const char *product_name;
  const char *environment;
  const char *device_name;
} boot_ui_plan;

typedef struct {
  size_t current_stage;
  boot_ui_status status;
  uint32_t progress_permille;
  const char *firmware_version;
  const char *darwinboot_version;
  const char *xnu_version;
  const char *payload_version;
  const char *error_title;
  const char *error_detail;
  const char *error_code;
} boot_ui_state;

typedef struct {
  char log_storage[BOOT_UI_LOG_CAPACITY][BOOT_UI_LOG_MESSAGE_BYTES];
  const char *log_order[BOOT_UI_LOG_CAPACITY];
  size_t log_head;
  size_t log_count;
} boot_ui_context;

int boot_ui_init(boot_ui_context *context);
int boot_ui_log(boot_ui_context *context, const char *text);
int boot_ui_clear_logs(boot_ui_context *context);
int boot_ui_context_render(boot_ui_context *context,
                           const boot_ui_framebuffer *framebuffer,
                           const boot_ui_plan *plan,
                           const boot_ui_state *state);

enum {
  BOOT_UI_OK = 0,
  BOOT_UI_ERROR_INVALID_ARGUMENT = -1,
  BOOT_UI_ERROR_BUFFER_TOO_SMALL = -2,
  BOOT_UI_ERROR_UNSUPPORTED_FORMAT = -3,
  BOOT_UI_ERROR_NO_STAGES = -4,
  BOOT_UI_ERROR_STAGE_OUT_OF_RANGE = -5
};

int boot_ui_render(const boot_ui_framebuffer *framebuffer,
                   const boot_ui_plan *plan,
                   const boot_ui_state *state);

const char *boot_ui_result_string(int result);
void boot_ui_get_last_track_rect(uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h);

#ifdef __cplusplus
}
#endif

#endif
