#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#define WEB_MAX_SOCKETS     5       // browser page + WebSocket + spare (CONFIG_LWIP_MAX_SOCKETS must cover it)

void web_server_start(void);

#endif // WEB_SERVER_H