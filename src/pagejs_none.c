/* pagejs_none.c - pagejs.h where there is no JavaScript: pages without. */
#include <stddef.h>
#include "pagejs.h"

int pagejs_on;
long pagejs_max_kb;
long pagejs_run_ms;

void pagejs_begin(struct doc *d, const struct url *base, const char *page_url,
	const struct js_host *host) { }
void pagejs_end(void) { pagejs_on = 0; }
int pagejs_step(int pictures, int (*poll)(void *ctx, int shown), void *ctx) { return PJS_IDLE; }
long pagejs_wait(void) { return -1; }
int pagejs_event(nodeid id, const char *type, const char *arg) { return 0; }
int pagejs_listens(nodeid id) { return 0; }
int pagejs_changed(void) { return 0; }
void pagejs_synced(void) { }
const unsigned char *pagejs_canvas(nodeid id, int *w, int *h, unsigned long *version) { return NULL; }
int pagejs_running(void) { return 0; }
int pagejs_fetching(void) { return 0; }
void pagejs_count(int *total, int *done) { *total = *done = 0; }
void pagejs_cancel(void) { }
