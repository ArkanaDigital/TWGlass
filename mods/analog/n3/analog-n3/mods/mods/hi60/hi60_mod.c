/* odji adapter for the N3 60 Mbps LCDC feeder (hi60_feed.c). */
#include <dlfcn.h>

#include "../../api.h"

int hi60_feed_init(void *(*loader_dlsym)(void *, const char *));

static void *hi60_dlsym(void *handle, const char *name)
{
    return dlsym(handle, name);
}

static int hi60_init(void)
{
    return hi60_feed_init(hi60_dlsym);
}

static const odji_mod_t MOD = {
    .name = "hi60-feed",
    .version = "0.1.0",
    .api_version = ODJI_MOD_API_VERSION,
    .init = hi60_init,
    .exit = NULL,
    .register_menu = NULL,
};

ODJI_MOD_API_EXPORT const odji_mod_t *odji_mod_entry(void)
{
    return &MOD;
}
