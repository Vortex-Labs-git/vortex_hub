#ifndef WEB_JSON_H
#define WEB_JSON_H

#include <stdbool.h>

/* Replies to the page (malloc'd JSON text, caller frees) */
char *web_json_hub_info(bool view_only);
char *web_json_hub_basic_info(void);
char *web_json_result(bool success, const char *message, bool restarting);
char *web_json_auth_required(const char *message);

#endif // WEB_JSON_H