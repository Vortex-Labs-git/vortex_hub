#ifndef WEB_EVENTS_H
#define WEB_EVENTS_H

#include <stdbool.h>

/*
 * One message from the page -> reply JSON (malloc'd, caller frees) or NULL.
 * authorized: in = this socket passed the passkey, out = new state.
 * view_only : browser is not on the hub Wi-Fi (no "set_..." events).
 */
char *web_events_process(const char *payload, bool *authorized, bool view_only);

#endif // WEB_EVENTS_H