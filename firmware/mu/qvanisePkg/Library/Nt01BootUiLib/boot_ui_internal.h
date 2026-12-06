#ifndef BOOT_UI_INTERNAL_H
#define BOOT_UI_INTERNAL_H

#include "boot_ui.h"

int boot_ui_render_snapshot(const boot_ui_framebuffer *framebuffer,
                            const boot_ui_plan *plan,
                            const boot_ui_state *state,
                            const char *const *logs,
                            size_t log_count);

#endif
