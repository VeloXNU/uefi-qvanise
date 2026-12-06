#include "boot_ui.h"
#include "boot_ui_internal.h"

#include <string.h>

static void reorder_logs(boot_ui_context *context) {
  size_t index;
  for (index = 0; index < context->log_count; ++index) {
    size_t slot = (context->log_head + index) % BOOT_UI_LOG_CAPACITY;
    context->log_order[index] = context->log_storage[slot];
  }
}

int boot_ui_init(boot_ui_context *context) {
  if (context == NULL) return BOOT_UI_ERROR_INVALID_ARGUMENT;
  memset(context, 0, sizeof(*context));
  return BOOT_UI_OK;
}

int boot_ui_log(boot_ui_context *context, const char *text) {
  size_t slot;
  size_t length;
  if (context == NULL || text == NULL || text[0] == '\0') {
    return BOOT_UI_ERROR_INVALID_ARGUMENT;
  }
  if (context->log_count < BOOT_UI_LOG_CAPACITY) {
    slot = (context->log_head + context->log_count) % BOOT_UI_LOG_CAPACITY;
    ++context->log_count;
  } else {
    slot = context->log_head;
    context->log_head = (context->log_head + 1) % BOOT_UI_LOG_CAPACITY;
  }
  length = strlen(text);
  if (length >= BOOT_UI_LOG_MESSAGE_BYTES) length = BOOT_UI_LOG_MESSAGE_BYTES - 1;
  memcpy(context->log_storage[slot], text, length);
  context->log_storage[slot][length] = '\0';
  reorder_logs(context);
  return BOOT_UI_OK;
}

int boot_ui_clear_logs(boot_ui_context *context) {
  if (context == NULL) return BOOT_UI_ERROR_INVALID_ARGUMENT;
  context->log_head = 0;
  context->log_count = 0;
  return BOOT_UI_OK;
}

int boot_ui_context_render(boot_ui_context *context,
                           const boot_ui_framebuffer *framebuffer,
                           const boot_ui_plan *plan,
                           const boot_ui_state *state) {
  if (context == NULL) return BOOT_UI_ERROR_INVALID_ARGUMENT;
  return boot_ui_render_snapshot(framebuffer, plan, state,
                                 context->log_count != 0 ? context->log_order : NULL,
                                 context->log_count);
}
